#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <jni.h>
#include <string>
#include <sstream>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>
#include <cstdlib>
#include <time.h>
#include <mutex>
#include <thread>
#include <chrono>
#include <cctype>
#include <cstring>
#include <arpa/inet.h>
#include <MelonDS.h>
#include <MelonDSAudio.h>
#include <RomGbaSlotConfig.h>
#include <android/asset_manager_jni.h>
#include "UriFileHandler.h"
#include "JniEnvHandler.h"
#include "AndroidMelonEventMessenger.h"
#include "MelonDSAndroidInterface.h"
#include "MelonDSAndroidConfiguration.h"
#include "MelonDSAndroidCameraHandler.h"
#include "RetroAchievementsMapper.h"
#include "performancehint/ThreadSafePerformanceHintSession.h"
#include "performancehint/PerformanceHintManagerFactory.h"

#include "Platform.h"
#include "LAN.h"
#include "EmulatorMessageQueueJNI.h"

enum GbaSlotType {
    NONE = 0,
    GBA_ROM = 1,
    RUMBLE_PAK = 2,
    MEMORY_EXPANSION = 3,
    MOTION_PAK_HOMEBREW = 4,
    MOTION_PAK_RETAIL = 5,
};

void* emulate(void*);
MelonDSAndroid::RomGbaSlotConfig* buildGbaSlotConfig(GbaSlotType slotType, const char* romPath, const char* savePath);

pthread_t emuThread;
pthread_mutex_t emuThreadMutex;
pthread_cond_t emuThreadCond;

std::atomic_bool started = false;
bool stop;
bool paused;
std::atomic_bool isThreadReallyPaused = false;
int observedFrames = 0;
float fps = 0;
int targetFps;
float fastForwardSpeedMultiplier;
bool limitFps = true;
bool isFastForwardEnabled = false;

jobject globalCameraManager;
MelonDSAndroidCameraHandler* androidCameraHandler;

static const int64_t FRAME_DURATION_60FPS_NS = 16666666;
static const int64_t FRAME_DURATION_1000FPS_NS = 1000000; // 1ms. Used as frame time when fast-forward is enabled
ThreadSafePerformanceHintSession* performanceHintSession = nullptr;

namespace {
// LAN-DIAG: LAN::Host is private; explicit instantiation may name it without patching the core.
struct LanHostTag { friend ENetHost* melonDS::LAN::* lanHostMember(LanHostTag); };
template <ENetHost* melonDS::LAN::* Member>
struct LanHostAccess { friend ENetHost* melonDS::LAN::* lanHostMember(LanHostTag) { return Member; } };
template struct LanHostAccess<&melonDS::LAN::Host>;
std::atomic_int lanDiagState = 0;

template <typename... Args>
void lanDiag(const char* fmt, Args... args)
{
    melonDS::Platform::Log(melonDS::Platform::LogLevel::Info, fmt, args...);
}

std::string oneLine(std::string text)
{
    for (char& c : text)
        if (std::iscntrl(static_cast<unsigned char>(c))) c = '?';
    return text;
}

enum class LanState : int32_t { Idle, Discovering, Hosting, Joined };
enum class LanOperation : int32_t { Host, Join, Discovery };
std::mutex lanControlMutex;
LanState lanState = LanState::Idle;
std::atomic_bool lanPumpActive = false;
std::thread lanPumpThread;

// Called with lanControlMutex held. The worker must not block on that mutex
// while its owner is joining it.
void stopLanPump()
{
    lanPumpActive = false;
    bool joinable = lanPumpThread.joinable();
    if (joinable) lanPumpThread.join();
    lanDiag("LAN-DIAG stopLanPump: %s", joinable ? "thread stopped" : "no thread running");
}

void startLanPump()
{
    if (started || lanState == LanState::Idle || lanPumpActive) {
        lanDiag("LAN-DIAG startLanPump: skipped started=%d lanState=%d active=%d",
                static_cast<int>(started), static_cast<int>(lanState), static_cast<int>(lanPumpActive.load()));
        return;
    }
    lanPumpActive = true;
    lanPumpThread = std::thread([] {
        lanDiag("LAN-DIAG pump: thread started");
        auto nextLog = std::chrono::steady_clock::now();
        unsigned processed = 0, busy = 0;
        while (lanPumpActive) {
            {
                std::unique_lock<std::mutex> lock(lanControlMutex, std::try_to_lock);
                if (lock.owns_lock() && lanPumpActive) {
                    melonDS::MPInterface::Get().Process();
                    processed++;
                } else if (!lock.owns_lock()) {
                    busy++;
                }
            }
            if (std::chrono::steady_clock::now() >= nextLog) {
                lanDiag("LAN-DIAG pump: alive lanState=%d isLAN=%d processed=%u lockBusy=%u",
                        lanDiagState.load(),
                        static_cast<int>(melonDS::MPInterface::GetType() == melonDS::MPInterface_LAN),
                        processed, busy);
                processed = busy = 0;
                nextLog = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        lanDiag("LAN-DIAG pump: thread exiting");
    });
    lanDiag("LAN-DIAG startLanPump: thread created lanState=%d", static_cast<int>(lanState));
}

void lanEvent(int type, int32_t value)
{
    MelonDSAndroid::fireEmulatorEvent(type, sizeof(value), &value);
}

void setLanState(LanState state)
{
    if (lanState != state) {
        lanState = state;
        lanDiagState = static_cast<int>(state);
        lanEvent(MelonDSAndroid::EVENT_LAN_STATE_CHANGED, static_cast<int32_t>(state));
    }
}

bool lanFailure(LanOperation operation, const char* reason)
{
    const char* names[] = { "Host", "Join", "Discovery" };
    lanDiag("LAN-DIAG lanFailure: op=%s reason=%s lanState=%d result=false",
            names[static_cast<int>(operation)], reason, static_cast<int>(lanState));
    lanEvent(MelonDSAndroid::EVENT_LAN_OPERATION_FAILED, static_cast<int32_t>(operation));
    return false;
}

melonDS::LAN& lan()
{
    // MPInterface::Set replaces the instance, so retain discovery when joining.
    if (melonDS::MPInterface::GetType() != melonDS::MPInterface_LAN)
        melonDS::MPInterface::Set(melonDS::MPInterface_LAN);
    return static_cast<melonDS::LAN&>(melonDS::MPInterface::Get());
}

bool javaUtf8(JNIEnv* env, jstring input, std::string& output)
{
    if (!input) return false;
    jclass stringClass = env->FindClass("java/lang/String");
    if (!stringClass) return false;
    jmethodID getBytes = env->GetMethodID(stringClass, "getBytes", "(Ljava/lang/String;)[B");
    jstring charset = env->NewStringUTF("UTF-8");
    if (!getBytes || !charset) return false;
    auto bytes = static_cast<jbyteArray>(env->CallObjectMethod(input, getBytes, charset));
    env->DeleteLocalRef(charset);
    env->DeleteLocalRef(stringClass);
    if (!bytes) return false;
    jsize size = env->GetArrayLength(bytes);
    output.resize(size);
    if (size) env->GetByteArrayRegion(bytes, 0, size, reinterpret_cast<jbyte*>(&output[0]));
    env->DeleteLocalRef(bytes);
    return !env->ExceptionCheck();
}

bool validText(const std::string& text, size_t maxBytes)
{
    if (text.empty() || text.size() > maxBytes || text.find('\0') != std::string::npos) return false;
    for (unsigned char c : text)
        if (!std::isspace(c)) return true;
    return false;
}

jstring fromUtf8(JNIEnv* env, const char* text, size_t maxBytes)
{
    jclass stringClass = env->FindClass("java/lang/String");
    if (!stringClass) return nullptr;
    jmethodID constructor = env->GetMethodID(stringClass, "<init>", "([BLjava/lang/String;)V");
    auto length = static_cast<jsize>(strnlen(text, maxBytes));
    jbyteArray bytes = env->NewByteArray(length);
    jstring charset = env->NewStringUTF("UTF-8");
    if (!constructor || !bytes || !charset) return nullptr;
    env->SetByteArrayRegion(bytes, 0, length, reinterpret_cast<const jbyte*>(text));
    auto result = static_cast<jstring>(env->NewObject(stringClass, constructor, bytes, charset));
    env->DeleteLocalRef(bytes);
    env->DeleteLocalRef(charset);
    env->DeleteLocalRef(stringClass);
    return result;
}

std::string ipv4(melonDS::u32 address)
{
    return std::to_string(address >> 24) + "." + std::to_string((address >> 16) & 255) + "." +
           std::to_string((address >> 8) & 255) + "." + std::to_string(address & 255);
}
}

int MelonDSAndroid::getLanDiagState()
{
    return lanDiagState;
}

extern "C"
{
JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_startLanHost(JNIEnv* env, jobject, jstring name, jint maxPlayers)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    std::string player;
    bool nameOk = javaUtf8(env, name, player);
    lanDiag("LAN-DIAG startLanHost: entry name='%s' maxPlayers=%d lanState=%d started=%d",
            oneLine(player).c_str(), static_cast<int>(maxPlayers), static_cast<int>(lanState), static_cast<int>(started));
    const char* guard = !nameOk ? "name conversion failed"
        : !validText(player, 31) ? "invalid name"
        : maxPlayers < 2 || maxPlayers > 16 ? "maxPlayers out of range"
        : lanState == LanState::Hosting || lanState == LanState::Joined ? "already hosting or joined"
        : nullptr;
    if (guard) return lanFailure(LanOperation::Host, guard);
    auto& interface = lan();
    if (lanState == LanState::Discovering) {
        interface.EndDiscovery();
        setLanState(LanState::Idle);
    }
    bool hosted = interface.StartHost(player.c_str(), maxPlayers);
    lanDiag("LAN-DIAG startLanHost: StartHost=%d enetHostNonNull=%d",
            static_cast<int>(hosted), static_cast<int>(interface.*lanHostMember(LanHostTag{}) != nullptr));
    if (!hosted) {
        stopLanPump();
        return lanFailure(LanOperation::Host, "StartHost returned false");
    }
    setLanState(LanState::Hosting);
    startLanPump();
    lanDiag("LAN-DIAG startLanHost: result=true lanState=%d", static_cast<int>(lanState));
    return true;
}

JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_startLanDiscovery(JNIEnv*, jobject)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    lanDiag("LAN-DIAG startLanDiscovery: entry lanState=%d started=%d",
            static_cast<int>(lanState), static_cast<int>(started));
    if (lanState == LanState::Discovering) {
        lanDiag("LAN-DIAG startLanDiscovery: result=true (already discovering)");
        return true;
    }
    if (lanState != LanState::Idle)
        return lanFailure(LanOperation::Discovery, "lanState not Idle");
    if (!lan().StartDiscovery())
        return lanFailure(LanOperation::Discovery, "StartDiscovery returned false");
    setLanState(LanState::Discovering);
    startLanPump();
    lanDiag("LAN-DIAG startLanDiscovery: result=true lanState=%d", static_cast<int>(lanState));
    return true;
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_stopLanDiscovery(JNIEnv*, jobject)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    if (lanState == LanState::Discovering) {
        stopLanPump();
        lan().EndDiscovery();
        setLanState(LanState::Idle);
    }
    if (lanState == LanState::Idle && melonDS::MPInterface::GetType() == melonDS::MPInterface_LAN)
        melonDS::MPInterface::Set(melonDS::MPInterface_Local);
}

JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_startLanClient(JNIEnv* env, jobject, jstring name, jstring hostname)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    std::string player, host;
    bool nameOk = javaUtf8(env, name, player);
    bool hostOk = nameOk && javaUtf8(env, hostname, host);
    lanDiag("LAN-DIAG startLanClient: entry name='%s' host='%s' lanState=%d started=%d",
            oneLine(player).c_str(), oneLine(host).c_str(), static_cast<int>(lanState), static_cast<int>(started));
    const char* guard = !nameOk ? "name conversion failed"
        : !hostOk ? "host conversion failed"
        : !validText(player, 31) ? "invalid name"
        : !validText(host, 253) ? "invalid host"
        : lanState == LanState::Hosting || lanState == LanState::Joined ? "already hosting or joined"
        : nullptr;
    if (guard) return lanFailure(LanOperation::Join, guard);
    ENetAddress resolved{};
    if (enet_address_set_host(&resolved, host.c_str()) != 0)
        return lanFailure(LanOperation::Join, "host address resolution failed");
    host = ipv4(ntohl(resolved.host));
    auto& interface = lan();
    bool wasDiscovering = lanState == LanState::Discovering;
    if (wasDiscovering) {
        interface.EndDiscovery();
        setLanState(LanState::Idle);
    }
    if (!interface.StartClient(player.c_str(), host.c_str())) {
        lanFailure(LanOperation::Join, "StartClient returned false");
        if (wasDiscovering) {
            if (interface.StartDiscovery()) setLanState(LanState::Discovering);
            else lanFailure(LanOperation::Discovery, "restart after failed join returned false");
        }
        if (lanState == LanState::Idle) stopLanPump();
        return false;
    }
    setLanState(LanState::Joined);
    startLanPump();
    lanDiag("LAN-DIAG startLanClient: result=true lanState=%d", static_cast<int>(lanState));
    return true;
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_endLanSession(JNIEnv*, jobject)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    stopLanPump();
    if (melonDS::MPInterface::GetType() == melonDS::MPInterface_LAN) {
        auto& interface = static_cast<melonDS::LAN&>(melonDS::MPInterface::Get());
        if (lanState == LanState::Discovering) interface.EndDiscovery();
        else if (lanState == LanState::Hosting || lanState == LanState::Joined) interface.EndSession();
        melonDS::MPInterface::Set(melonDS::MPInterface_Local);
    }
    setLanState(LanState::Idle);
}

JNIEXPORT jint JNICALL
Java_me_magnum_melonds_MelonEmulator_getLanState(JNIEnv*, jobject)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    return static_cast<jint>(lanState);
}

JNIEXPORT jobjectArray JNICALL
Java_me_magnum_melonds_MelonEmulator_getLanDiscoveryList(JNIEnv* env, jobject)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    std::map<melonDS::u32, melonDS::LAN::DiscoveryData> list;
    if (lanState == LanState::Discovering || lanState == LanState::Hosting) {
        auto& interface = lan();
        list = interface.GetDiscoveryList();
    }
    jclass cls = env->FindClass("me/magnum/melonds/impl/emulator/LanLobby");
    if (!cls) return nullptr;
    jmethodID ctor = env->GetMethodID(cls, "<init>", "(Ljava/lang/String;Ljava/lang/String;III)V");
    if (!ctor) return nullptr;
    jobjectArray result = env->NewObjectArray(static_cast<jsize>(list.size()), cls, nullptr);
    if (!result) return nullptr;
    jsize i = 0;
    for (const auto& entry : list) {
        jstring host = env->NewStringUTF(ipv4(entry.first).c_str());
        jstring name = fromUtf8(env, entry.second.SessionName, sizeof(entry.second.SessionName));
        if (!host || !name) return nullptr;
        jobject item = env->NewObject(cls, ctor, host, name, static_cast<jint>(entry.second.NumPlayers),
                                      static_cast<jint>(entry.second.MaxPlayers), static_cast<jint>(entry.second.Status));
        if (!item) return nullptr;
        env->SetObjectArrayElement(result, i++, item);
        env->DeleteLocalRef(host);
        env->DeleteLocalRef(name);
        env->DeleteLocalRef(item);
    }
    return result;
}

JNIEXPORT jobjectArray JNICALL
Java_me_magnum_melonds_MelonEmulator_getLanPlayerList(JNIEnv* env, jobject)
{
    std::lock_guard<std::mutex> lock(lanControlMutex);
    std::vector<melonDS::LAN::Player> list;
    if (lanState == LanState::Hosting || lanState == LanState::Joined) {
        auto& interface = lan();
        list = interface.GetPlayerList();
    }
    jclass cls = env->FindClass("me/magnum/melonds/impl/emulator/LanPlayer");
    if (!cls) return nullptr;
    jmethodID ctor = env->GetMethodID(cls, "<init>", "(ILjava/lang/String;ILjava/lang/String;JZ)V");
    if (!ctor) return nullptr;
    jobjectArray result = env->NewObjectArray(static_cast<jsize>(list.size()), cls, nullptr);
    if (!result) return nullptr;
    jsize i = 0;
    for (const auto& player : list) {
        jstring name = fromUtf8(env, player.Name, sizeof(player.Name));
        // Player addresses are ENet network-order values; discovery keys are host-order.
        jstring address = env->NewStringUTF(ipv4(ntohl(player.Address)).c_str());
        if (!name || !address) return nullptr;
        jobject item = env->NewObject(cls, ctor, static_cast<jint>(player.ID), name,
                                      static_cast<jint>(player.Status), address,
                                      static_cast<jlong>(player.Ping), static_cast<jboolean>(player.IsLocalPlayer));
        if (!item) return nullptr;
        env->SetObjectArrayElement(result, i++, item);
        env->DeleteLocalRef(name);
        env->DeleteLocalRef(address);
        env->DeleteLocalRef(item);
    }
    return result;
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_setupEmulator(JNIEnv* env, jobject thiz, jobject emulatorConfiguration, jobject cameraManager, jobject screenshotBuffer)
{
    MelonDSAndroid::EmulatorConfiguration finalEmulatorConfiguration = MelonDSAndroidConfiguration::buildEmulatorConfiguration(env, emulatorConfiguration);
    fastForwardSpeedMultiplier = finalEmulatorConfiguration.fastForwardSpeedMultiplier;

    globalCameraManager = env->NewGlobalRef(cameraManager);

    auto androidEventMessenger = std::make_shared<AndroidMelonEventMessenger>();
    androidCameraHandler = new MelonDSAndroidCameraHandler(jniEnvHandler, globalCameraManager);
    u32* screenshotBufferPointer = (u32*) env->GetDirectBufferAddress(screenshotBuffer);

    MelonDSAndroid::setConfiguration(std::move(finalEmulatorConfiguration));
    MelonDSAndroid::setup(androidCameraHandler, std::move(androidEventMessenger), screenshotBufferPointer, 0);
    paused = false;
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_setupCheats(JNIEnv* env, jobject thiz, jobjectArray cheats)
{
    jsize cheatCount = env->GetArrayLength(cheats);
    if (cheatCount < 1) {
        MelonDSAndroid::setCodeList(std::list<MelonDSAndroid::Cheat>());
        return;
    }

    jclass cheatClass = env->GetObjectClass(env->GetObjectArrayElement(cheats, 0));
    jfieldID codeField = env->GetFieldID(cheatClass, "code", "Ljava/lang/String;");

    std::list<MelonDSAndroid::Cheat> internalCheats;

    for (int i = 0; i < cheatCount; ++i) {
        jobject cheat = env->GetObjectArrayElement(cheats, i);
        jstring code = (jstring) env->GetObjectField(cheat, codeField);
        const char* codeStringPtr = env->GetStringUTFChars(code, JNI_FALSE);
        std::string codeString = codeStringPtr;
        // Since each part of a cheat code has 8 characters (4 bytes), we can add 1 to the length (to ensure that each part has a matching space separator) and divide by 9
        // (part length + space separator) to calculate the total number of parts in the cheat
        size_t codeLength = (codeString.size() + 1) / 9;

        bool isBad = false;
        std::size_t start = 0;
        std::size_t end = 0;

        MelonDSAndroid::Cheat internalCheat;
        internalCheat.code.reserve(codeLength);

        // Split code string into sections separated by a space
        while ((end = codeString.find(' ', start)) != std::string::npos) {
            if (end != start) {
                char* endPointer;
                std::string sectionString = codeString.substr(start, end - start);
                // Each code section must be 4 bytes (8 hex characters)
                if (sectionString.size() != 8) {
                    isBad = true;
                    break;
                }

                unsigned long section = strtoul(sectionString.c_str(), &endPointer, 16);
                if (*endPointer == 0) {
                    internalCheat.code.push_back((u32) section);
                } else {
                    isBad = true;
                    break;
                }
            }
            start = end + 1;
        }

        if (!isBad && end != start) {
            char* endPointer;
            std::string sectionString = codeString.substr(start, end - start);
            if (sectionString.size() != 8) {
                isBad = true;
            } else {
                unsigned long section = strtoul(sectionString.c_str(), &endPointer, 16);
                internalCheat.code.push_back((u32) section);
            }
        }

        env->ReleaseStringUTFChars(code, codeStringPtr);

        if (isBad) {
            continue;
        }

        internalCheats.push_back(internalCheat);
    }

    MelonDSAndroid::setCodeList(internalCheats);
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_setupAchievements(JNIEnv* env, jobject thiz, jobjectArray achievements, jobjectArray leaderboards, jstring richPresenceScript)
{
    std::list<MelonDSAndroid::RetroAchievements::RAAchievement> internalAchievements;
    std::list<MelonDSAndroid::RetroAchievements::RALeaderboard> internalLeaderboards;
    mapAchievementsFromJava(env, achievements, internalAchievements);
    mapLeaderboardsFromJava(env, leaderboards, internalLeaderboards);

    std::optional<std::string> richPresence = std::nullopt;

    if (richPresenceScript != nullptr)
    {
        jboolean isStringCopy;
        const char* richPresenceString = env->GetStringUTFChars(richPresenceScript, &isStringCopy);
        richPresence = richPresenceString;

        if (isStringCopy)
            env->ReleaseStringUTFChars(richPresenceScript, richPresenceString);
    }

    MelonDSAndroid::setupAchievements(internalAchievements, internalLeaderboards, richPresence);
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_unloadRetroAchievementsData(JNIEnv* env, jobject thiz)
{
    MelonDSAndroid::unloadRetroAchievementsData();
}

JNIEXPORT jstring JNICALL
Java_me_magnum_melonds_MelonEmulator_getRichPresenceStatus(JNIEnv* env, jobject thiz)
{
    std::string richPresenceString = MelonDSAndroid::getRichPresenceStatus();
    if (richPresenceString.empty())
        return nullptr;
    else
        return env->NewStringUTF(richPresenceString.c_str());
}

JNIEXPORT jobjectArray JNICALL
Java_me_magnum_melonds_MelonEmulator_getRuntimeAchievements(JNIEnv* env, jobject thiz)
{
    jclass simpleRuntimeAchievementClass = env->FindClass("me/magnum/melonds/domain/model/retroachievements/RASimpleRuntimeAchievement");
    jmethodID simpleRuntimeAchievementConstructor = env->GetMethodID(simpleRuntimeAchievementClass, "<init>", "(JII)V");

    auto runtimeAchievements = MelonDSAndroid::getRuntimeAchievements();

    jobjectArray achievements = env->NewObjectArray(runtimeAchievements.size(), simpleRuntimeAchievementClass, nullptr);

    int index = 0;
    for (const auto &item: runtimeAchievements)
    {
        jobject simpleRuntimeAchievement = env->NewObject(simpleRuntimeAchievementClass, simpleRuntimeAchievementConstructor, item.id, (jint) item.value, (jint) item.target);
        env->SetObjectArrayElement(achievements, index++, simpleRuntimeAchievement);
    }

    return achievements;
}

JNIEXPORT jint JNICALL
Java_me_magnum_melonds_MelonEmulator_loadRomInternal(JNIEnv* env, jobject thiz, jstring romPath, jstring sramPath, jint gbaSlotType, jstring gbaRomPath, jstring gbaSramPath)
{
    jboolean isCopy = JNI_FALSE;
    const char* rom = romPath == nullptr ? nullptr : env->GetStringUTFChars(romPath, &isCopy);
    const char* sram = sramPath == nullptr ? nullptr : env->GetStringUTFChars(sramPath, &isCopy);
    const char* gbaRom = gbaRomPath == nullptr ? nullptr : env->GetStringUTFChars(gbaRomPath, &isCopy);
    const char* gbaSram = gbaSramPath == nullptr ? nullptr : env->GetStringUTFChars(gbaSramPath, &isCopy);

    MelonDSAndroid::RomGbaSlotConfig* gbaSlotConfig = buildGbaSlotConfig((GbaSlotType) gbaSlotType, gbaRom, gbaSram);
    int result = MelonDSAndroid::loadRom(rom, sram, gbaSlotConfig);
    delete gbaSlotConfig;

    if (isCopy == JNI_TRUE) {
        if (romPath) env->ReleaseStringUTFChars(romPath, rom);
        if (sramPath) env->ReleaseStringUTFChars(sramPath, sram);
        if (gbaRomPath) env->ReleaseStringUTFChars(gbaRomPath, gbaRom);
        if (gbaSramPath) env->ReleaseStringUTFChars(gbaSramPath, gbaSram);
    }

    return result;
}

JNIEXPORT jint JNICALL
Java_me_magnum_melonds_MelonEmulator_bootFirmwareInternal(JNIEnv* env, jobject thiz) {
    return MelonDSAndroid::bootFirmware();
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_startEmulation(JNIEnv* env, jobject thiz)
{
    stop = false;
    isThreadReallyPaused = false;
    limitFps = true;
    targetFps = 60;
    isFastForwardEnabled = false;

    pthread_mutex_init(&emuThreadMutex, NULL);
    pthread_cond_init(&emuThreadCond, NULL);
    {
        std::lock_guard<std::mutex> lock(lanControlMutex);
        stopLanPump();
        started = true;
        pthread_create(&emuThread, NULL, emulate, NULL);
    }
    pthread_setname_np(emuThread, "EmulatorThread");

}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_presentFrame(JNIEnv* env, jobject thiz, jlong deadlineNs, jobject renderFrameCallback)
{
    jclass presentFrameWrapperClass = env->GetObjectClass(renderFrameCallback);
    jmethodID renderFrameMethodId = env->GetMethodID(presentFrameWrapperClass, "renderFrame", "(ZI)V");

    std::optional<std::chrono::time_point<std::chrono::steady_clock>> deadlineTime;
    if (deadlineNs > 0)
    {
        std::chrono::nanoseconds deadline(deadlineNs);
        deadlineTime = std::make_optional(std::chrono::time_point<std::chrono::steady_clock>(deadline));
    }
    else
    {
        deadlineTime = std::nullopt;
    }

    Frame* presentationFrame = MelonDSAndroid::getPresentationFrame(deadlineTime);
    EGLDisplay currentDisplay = eglGetCurrentDisplay();

    if (presentationFrame != nullptr && presentationFrame->presentFence)
    {
        eglDestroySyncKHR(currentDisplay, presentationFrame->presentFence);
        presentationFrame->presentFence = 0;
    }

    if (presentationFrame != nullptr)
    {
        eglWaitSyncKHR(currentDisplay, presentationFrame->renderFence, 0);
        env->CallVoidMethod(renderFrameCallback, renderFrameMethodId, true, (jint) presentationFrame->frameTexture);
        EGLSyncKHR presentFence = eglCreateSyncKHR(currentDisplay, EGL_SYNC_FENCE_KHR, nullptr);
        presentationFrame->presentFence = presentFence;
    }
    else
    {
        env->CallVoidMethod(renderFrameCallback, renderFrameMethodId, false, 0);
    }
}

JNIEXPORT jfloat JNICALL
Java_me_magnum_melonds_MelonEmulator_getFPS(JNIEnv* env, jobject thiz)
{
    return fps;
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_pauseEmulation(JNIEnv* env, jobject thiz)
{
    if (started) {
        pthread_mutex_lock(&emuThreadMutex);
    }

    if (!stop) {
        paused = true;
    }

    if (started) {
        pthread_mutex_unlock(&emuThreadMutex);
    }

    MelonDSAndroid::pause();
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_resumeEmulation(JNIEnv* env, jobject thiz)
{
    if (started) {
        pthread_mutex_lock(&emuThreadMutex);
    }

    if (!stop) {
        paused = false;
        MelonDSAndroid::resume();
        if (started) {
            pthread_cond_broadcast(&emuThreadCond);
        }
    }

    if (started) {
        pthread_mutex_unlock(&emuThreadMutex);
    }
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_resetEmulation(JNIEnv* env, jobject thiz) {
    pthread_mutex_lock(&emuThreadMutex);
    if (!stop) {
        if (paused) {
            pthread_mutex_unlock(&emuThreadMutex);
        } else {
            pthread_mutex_unlock(&emuThreadMutex);
            Java_me_magnum_melonds_MelonEmulator_pauseEmulation(env, thiz);
        }

        // Make sure that the thread is really paused to avoid data corruption
        while (!isThreadReallyPaused);
        MelonDSAndroid::reset();
        Java_me_magnum_melonds_MelonEmulator_resumeEmulation(env, thiz);
    } else {
        // If the emulation is stopping, just ignore it
        pthread_mutex_unlock(&emuThreadMutex);
    }
}

JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_saveStateInternal(JNIEnv* env, jobject thiz, jstring path)
{
    const char* saveStatePath = path == nullptr ? nullptr : env->GetStringUTFChars(path, JNI_FALSE);
    return MelonDSAndroid::saveState(saveStatePath);
}

JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_loadStateInternal(JNIEnv* env, jobject thiz, jstring path)
{
    const char* saveStatePath = path == nullptr ? nullptr : env->GetStringUTFChars(path, JNI_FALSE);
    return MelonDSAndroid::loadState(saveStatePath);
}

JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_loadRewindState(JNIEnv* env, jobject thiz, jobject rewindSaveState) {
    bool result = true;

    pthread_mutex_lock(&emuThreadMutex);
    if (!stop) {
        bool wasPaused = paused;
        if (paused) {
            pthread_mutex_unlock(&emuThreadMutex);
        } else {
            pthread_mutex_unlock(&emuThreadMutex);
            Java_me_magnum_melonds_MelonEmulator_pauseEmulation(env, thiz);
        }

        jclass rewindSaveStateClass = env->FindClass("me/magnum/melonds/ui/emulator/rewind/model/RewindSaveState");
        jfieldID bufferField = env->GetFieldID(rewindSaveStateClass, "buffer", "Ljava/nio/ByteBuffer;");
        jfieldID bufferContentSizeField = env->GetFieldID(rewindSaveStateClass, "bufferContentSize", "J");
        jfieldID screenshotBufferField = env->GetFieldID(rewindSaveStateClass, "screenshotBuffer", "Ljava/nio/ByteBuffer;");
        jfieldID frameField = env->GetFieldID(rewindSaveStateClass, "frame", "I");
        jobject buffer = env->GetObjectField(rewindSaveState, bufferField);
        jlong bufferContentSize = env->GetLongField(rewindSaveState, bufferContentSizeField);
        jobject screenshotBuffer = env->GetObjectField(rewindSaveState, screenshotBufferField);
        jint frame = (int) env->GetIntField(rewindSaveState, frameField);

        // Make sure that the thread is really paused to avoid data corruption
        while (!isThreadReallyPaused);

        melonDS::RewindSaveState state = melonDS::RewindSaveState {
            .buffer = (u8*) env->GetDirectBufferAddress(buffer),
            .bufferSize = (u32) env->GetDirectBufferCapacity(buffer),
            .bufferContentSize = (u32) bufferContentSize,
            .screenshot = (u8*) env->GetDirectBufferAddress(screenshotBuffer),
            .screenshotSize = (u32) env->GetDirectBufferCapacity(screenshotBuffer),
            .frame = frame
        };

        result = MelonDSAndroid::loadRewindState(state);

        // Resume emulation if it was running
        if (!wasPaused) {
            Java_me_magnum_melonds_MelonEmulator_resumeEmulation(env, thiz);
        }
    } else {
        // If the emulation is stopping, just ignore it
        pthread_mutex_unlock(&emuThreadMutex);
    }

    return result;
}

JNIEXPORT jobject JNICALL
Java_me_magnum_melonds_MelonEmulator_getRewindWindow(JNIEnv* env, jobject thiz) {
    auto currentRewindWindow = MelonDSAndroid::getRewindWindow();

    jclass rewindSaveStateClass = env->FindClass("me/magnum/melonds/ui/emulator/rewind/model/RewindSaveState");
    jmethodID rewindSaveStateConstructor = env->GetMethodID(rewindSaveStateClass, "<init>", "(Ljava/nio/ByteBuffer;JLjava/nio/ByteBuffer;I)V");

    jclass listClass = env->FindClass("java/util/ArrayList");
    jmethodID listConstructor = env->GetMethodID(listClass, "<init>", "()V");
    jmethodID listAddMethod = env->GetMethodID(listClass, "add", "(ILjava/lang/Object;)V");
    jobject rewindStateList = env->NewObject(listClass, listConstructor);

    int index = 0;
    for (auto state : currentRewindWindow.rewindStates) {
        jobject stateBuffer = env->NewDirectByteBuffer(state.buffer, state.bufferSize);
        jobject stateScreenshot = env->NewDirectByteBuffer(state.screenshot, state.screenshotSize);
        jobject rewindSaveState = env->NewObject(rewindSaveStateClass, rewindSaveStateConstructor, stateBuffer, (jlong) state.bufferContentSize, stateScreenshot, state.frame);
        env->CallVoidMethod(rewindStateList, listAddMethod, index++, rewindSaveState);
    }

    jclass rewindWindowClass = env->FindClass("me/magnum/melonds/ui/emulator/rewind/model/RewindWindow");
    jmethodID rewindWindowConstructor = env->GetMethodID(rewindWindowClass, "<init>", "(ILjava/util/ArrayList;)V");
    jobject rewindWindow = env->NewObject(rewindWindowClass, rewindWindowConstructor, currentRewindWindow.currentFrame, rewindStateList);
    return rewindWindow;
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_stopEmulation(JNIEnv* env, jobject thiz)
{
    if (started)
    {
        pthread_mutex_lock(&emuThreadMutex);
        stop = true;
        paused = false;
        pthread_cond_broadcast(&emuThreadCond);
        pthread_mutex_unlock(&emuThreadMutex);

        pthread_join(emuThread, NULL);
        pthread_mutex_destroy(&emuThreadMutex);
        pthread_cond_destroy(&emuThreadCond);
    }

    MelonDSAndroid::cleanup();

    env->DeleteGlobalRef(globalCameraManager);

    globalCameraManager = nullptr;

    delete androidCameraHandler;

    {
        std::lock_guard<std::mutex> lock(lanControlMutex);
        started = false;
        startLanPump();
    }
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_onScreenTouch(JNIEnv* env, jobject thiz, jint x, jint y)
{
    MelonDSAndroid::touchScreen(x, y);
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_onScreenRelease(JNIEnv* env, jobject thiz)
{
    MelonDSAndroid::releaseScreen();
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_onKeyPress(JNIEnv* env, jobject thiz, jint key)
{
    MelonDSAndroid::pressKey(key);
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_onKeyRelease(JNIEnv* env, jobject thiz, jint key)
{
    MelonDSAndroid::releaseKey(key);
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_updateMotionData(JNIEnv* env, jobject thiz, jfloat ax, jfloat ay, jfloat az, jfloat rx, jfloat ry, jfloat rz)
{
    MelonDSAndroid::updateMotionData(ax, ay, az, rx, ry, rz);
}

JNIEXPORT jboolean JNICALL
Java_me_magnum_melonds_MelonEmulator_takeScreenshot(JNIEnv* env, jobject thiz)
{
    return MelonDSAndroid::takeScreenshot();
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_setFastForwardEnabled(JNIEnv* env, jobject thiz, jboolean enabled)
{
    isFastForwardEnabled = enabled;
    if (enabled) {
        limitFps = fastForwardSpeedMultiplier > 0;
        targetFps = 60 * fastForwardSpeedMultiplier;
    } else {
        limitFps = true;
        targetFps = 60;
    }

    if (performanceHintSession != nullptr) {
        if (enabled) {
            if (fastForwardSpeedMultiplier > 0) {
                auto frameDurationNs = static_cast<int64_t>(FRAME_DURATION_60FPS_NS / fastForwardSpeedMultiplier);
                performanceHintSession->updateTargetWorkDuration(frameDurationNs);
            } else {
                performanceHintSession->updateTargetWorkDuration(FRAME_DURATION_1000FPS_NS);
            }
        } else {
            performanceHintSession->updateTargetWorkDuration(FRAME_DURATION_60FPS_NS);
        }
    }
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_setMicrophoneEnabled(JNIEnv* env, jobject thiz, jboolean enabled)
{
    if (enabled)
        MelonDSAndroid::userEnableMic();
    else
        MelonDSAndroid::userDisableMic();
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_MelonEmulator_updateEmulatorConfiguration(JNIEnv* env, jobject thiz, jobject emulatorConfiguration)
{
    MelonDSAndroid::EmulatorConfiguration newConfiguration = MelonDSAndroidConfiguration::buildEmulatorConfiguration(env, emulatorConfiguration);

    fastForwardSpeedMultiplier = newConfiguration.fastForwardSpeedMultiplier;

    MelonDSAndroid::updateEmulatorConfiguration(std::make_unique<MelonDSAndroid::EmulatorConfiguration>(std::move(newConfiguration)));

    if (isFastForwardEnabled) {
        limitFps = fastForwardSpeedMultiplier > 0;
        targetFps = 60 * fastForwardSpeedMultiplier;

        if (performanceHintSession != nullptr) {
            if (fastForwardSpeedMultiplier > 0) {
                auto frameDurationNs = static_cast<int64_t>(FRAME_DURATION_60FPS_NS / fastForwardSpeedMultiplier);
                performanceHintSession->updateTargetWorkDuration(frameDurationNs);
            } else {
                performanceHintSession->updateTargetWorkDuration(FRAME_DURATION_1000FPS_NS);
            }
        }
    }
}
}

MelonDSAndroid::RomGbaSlotConfig* buildGbaSlotConfig(GbaSlotType slotType, const char* romPath, const char* savePath)
{
    if (slotType == GbaSlotType::GBA_ROM && romPath != nullptr)
    {
        MelonDSAndroid::RomGbaSlotConfigGbaRom* gbaSlotConfigGbaRom = new MelonDSAndroid::RomGbaSlotConfigGbaRom {
            .romPath = std::string(romPath),
            .savePath = savePath ? std::string(savePath) : "",
        };
        return (MelonDSAndroid::RomGbaSlotConfig*) gbaSlotConfigGbaRom;
    }
    else if (slotType == GbaSlotType::RUMBLE_PAK)
    {
        return (MelonDSAndroid::RomGbaSlotConfig*) new MelonDSAndroid::RomGbaSlotRumblePak;
    }
    else if (slotType == GbaSlotType::MEMORY_EXPANSION)
    {
        return (MelonDSAndroid::RomGbaSlotConfig*) new MelonDSAndroid::RomGbaSlotConfigMemoryExpansion;
    }
    else if (slotType == GbaSlotType::MOTION_PAK_HOMEBREW)
    {
        return (MelonDSAndroid::RomGbaSlotConfig*) new MelonDSAndroid::RomGbaSlotMotionPakHomebrew;
    }
    else if (slotType == GbaSlotType::MOTION_PAK_RETAIL)
    {
        return (MelonDSAndroid::RomGbaSlotConfig*) new MelonDSAndroid::RomGbaSlotMotionPakRetail;
    }
    else
    {
        return (MelonDSAndroid::RomGbaSlotConfig*) new MelonDSAndroid::RomGbaSlotConfigNone;
    }
}

double getCurrentMillis() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec * 1000.0) + now.tv_nsec / 1000000.0;
}

void* emulate(void*)
{
    double startTick = getCurrentMillis();
    double lastTick = startTick;
    double lastMeasureFpsTick = startTick;
    double frameLimitError = 0.0;

    MelonDSAndroid::start();

    auto manager = PerformanceHintManagerFactory::create(jniEnvHandler);
    performanceHintSession = new ThreadSafePerformanceHintSession(std::move(manager));
    if (performanceHintSession != nullptr) {
        performanceHintSession->createSession(gettid(), FRAME_DURATION_60FPS_NS);
    }

    for (;;)
    {
        pthread_mutex_lock(&emuThreadMutex);
        if (paused) {
            isThreadReallyPaused = true;
            while (paused && !stop)
                pthread_cond_wait(&emuThreadCond, &emuThreadMutex);

            frameLimitError = 0;
            lastTick = getCurrentMillis();
            isThreadReallyPaused = false;
        }

        if (stop) {
            pthread_mutex_unlock(&emuThreadMutex);
            break;
        }

        pthread_mutex_unlock(&emuThreadMutex);

        auto frameStart = std::chrono::steady_clock::now();

        u32 nLines = MelonDSAndroid::loop();

        auto frameDuration = std::chrono::steady_clock::now() - frameStart;
        if (performanceHintSession != nullptr)
            performanceHintSession->reportActualWorkDuration(std::chrono::nanoseconds(frameDuration).count());

        double currentTick = getCurrentMillis();
        double delay = currentTick - lastTick;

        // All times are in ms
        double frameTimeStep = (double) nLines / ((float) targetFps * 263.0) * 1000.0;
        if (frameTimeStep < 1)
            frameTimeStep = 1;

        if (limitFps)
        {
            frameLimitError += frameTimeStep - delay;
            if (frameLimitError < -frameTimeStep)
                frameLimitError = -frameTimeStep;
            if (frameLimitError > frameTimeStep)
                frameLimitError = frameTimeStep;

            if (round(frameLimitError) > 0.0)
            {
                timespec sleepTime = {
                    .tv_sec = 0,
                    .tv_nsec = (long) (frameLimitError * 1000000),
                };
                clock_nanosleep(CLOCK_MONOTONIC, 0, &sleepTime, nullptr);
                double timeAfterSleep = getCurrentMillis();
                frameLimitError -= timeAfterSleep - currentTick;
                currentTick = timeAfterSleep;
            }

            lastTick = currentTick;
        } else {
            frameLimitError = 0;
            lastTick = getCurrentMillis();
        }

        observedFrames++;
        if (observedFrames >= 30) {
            fps = (observedFrames * 1000.0) / (lastTick - lastMeasureFpsTick);
            lastMeasureFpsTick = lastTick;
            observedFrames = 0;
        }
    }

    if (performanceHintSession != nullptr) {
        performanceHintSession->destroySession();

        delete performanceHintSession;
        performanceHintSession = nullptr;
    }

    MelonDSAndroid::stop();
    pthread_exit(NULL);
}
