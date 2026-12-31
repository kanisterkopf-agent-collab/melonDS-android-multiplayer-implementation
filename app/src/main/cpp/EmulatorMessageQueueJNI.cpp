#include <jni.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#include <mutex>
#include <sys/uio.h>
#include <Platform.h>

// messagePipes[0] -> read
// messagePipes[1] -> write
static int messagePipes[2] = { -1, -1 };
static std::mutex messagePipeMutex;

extern "C"
{

JNIEXPORT jint JNICALL
Java_me_magnum_melonds_impl_emulator_EmulatorMessageQueue_initMessagePipe(JNIEnv* env, jobject thiz)
{
    std::lock_guard<std::mutex> lock(messagePipeMutex);
    if (messagePipes[0] != -1) {
        return messagePipes[0];
    }

    if (pipe(messagePipes) == -1) {
        melonDS::Platform::Log(melonDS::Platform::LogLevel::Error, "Failed to create message queue pipes");
        return -1;
    }

    // Make read end non-blocking
    int flags = fcntl(messagePipes[0], F_GETFL, 0);
    fcntl(messagePipes[0], F_SETFL, flags | O_NONBLOCK);

    return messagePipes[0];
}

JNIEXPORT void JNICALL
Java_me_magnum_melonds_impl_emulator_EmulatorMessageQueue_closeMessagePipe(JNIEnv* env, jobject thiz)
{
    std::lock_guard<std::mutex> lock(messagePipeMutex);
    if (messagePipes[0] != -1) {
        close(messagePipes[0]);
        messagePipes[0] = -1;
    }
    if (messagePipes[1] != -1) {
        close(messagePipes[1]);
        messagePipes[1] = -1;
    }
}

}

namespace MelonDSAndroid {
    void fireEmulatorEvent(int type, int dataLength, void* data) {
        std::lock_guard<std::mutex> lock(messagePipeMutex);
        if (messagePipes[1] == -1) {
            return;
        }
        if (dataLength < 0 || dataLength > 128 || (dataLength > 0 && data == nullptr)) {
            melonDS::Platform::Log(melonDS::Platform::LogLevel::Error, "Invalid emulator event payload length: %d", dataLength);
            return;
        }

        struct {
            int type;
            int dataLength;
        } event = { type, dataLength };

        iovec parts[] = {{&event, sizeof(event)}, {data, static_cast<size_t>(dataLength)}};
        ssize_t written;
        do {
            written = writev(messagePipes[1], parts, dataLength > 0 ? 2 : 1);
        } while (written < 0 && errno == EINTR);
        if (written != static_cast<ssize_t>(sizeof(event) + dataLength))
            melonDS::Platform::Log(melonDS::Platform::LogLevel::Error, "Failed to write emulator event %d", type);
    }
}