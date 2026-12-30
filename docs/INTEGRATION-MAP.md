# LAN multiplayer integration map

This map records the current Android JNI, event, emulator-lifecycle, and core LAN
integration points for M1 (JNI surface) and M2 (Kotlin UI). The Qt frontend is
the behavior reference; its exact host/join flow is mapped below.

## 1. JNI and event plumbing

### JNI method binding

`app/src/main/cpp/MelonDSAndroidJNI.cpp` exports JNI functions with
`JNIEXPORT ... JNICALL` and symbols of the form
`Java_me_magnum_melonds_MelonEmulator_<method>`. For example,
`Java_me_magnum_melonds_MelonEmulator_startEmulation` implements the
`external fun startEmulation()` declaration on the Kotlin singleton
`MelonEmulator` in `app/src/main/java/me/magnum/melonds/MelonEmulator.kt`.
The file uses name-based JNI exports; it does not register these methods with
`RegisterNatives`. `EmulatorMessageQueueJNI.cpp` uses the same convention for
the private `external` methods `initMessagePipe()` and `closeMessagePipe()` on
`EmulatorMessageQueue`.

### Core-to-Kotlin events

The existing event path is:

1. Core callbacks call `AndroidMelonEventMessenger` methods, such as
   `onRumbleStart()` or `onAchievementTriggered()` in
   `app/src/main/cpp/AndroidMelonEventMessenger.cpp`.
2. Those methods call `MelonDSAndroid::fireEmulatorEvent()` in
   `EmulatorMessageQueueJNI.cpp`, writing a native-endian record consisting of
   two `int`s (`type`, `dataLength`) followed by the optional payload.
3. `EmulatorMessageQueue.kt` creates the native pipe on its `HandlerThread`,
   watches the read descriptor with `Looper.queue.addOnFileDescriptorEventListener`,
   maps event IDs through `EmulatorEventType`, and invokes its `EventHandler`.
4. `AndroidEmulatorManager.kt` supplies that handler, decodes the payload and
   publishes app-facing events through `_emulatorEvents` or
   `achievementsSharedFlow`.

`AndroidMelonEventMessenger.h` and `EmulatorEventType.kt` keep the current event
IDs in sync (rumble 100–102, RetroAchievements 200–213). The Kotlin message
queue's payload buffer is 128 bytes. Keep new event records bounded and
consistent with the existing native-endian encoding; send lobby/player
collections as queried snapshots rather than assuming an entire list fits in
one pipe event.

## 2. Emulator lifecycle and multiplayer hooks

`EmulatorSession.kt` currently tracks RetroAchievements session flags and
session type only. `EmulatorViewModel.kt` calls `startEmulatorSession()` when
launching a ROM or firmware and `resetEmulatorState()` resets that state.
`EmulatorSession` is therefore not itself the owner of a LAN connection.

`AndroidEmulatorManager.kt` owns native emulator startup and shutdown:

- `loadRom()` configures and loads the ROM, starts `messageQueue`, then calls
  `MelonEmulator.startEmulation()`.
- `loadFirmware()` similarly starts the message queue and emulation after a
  successful firmware boot.
- `stopEmulator()` calls `MelonEmulator.stopEmulation()`, stops the camera
  source, and stops the message queue. `cleanEmulator()` disposes the camera
  and cleans up the queue.
- Pause/resume are separate native calls; they do not currently stop the
  emulator session. State loading is currently gated by
  `EmulatorSession.areSaveStateLoadsAllowed()` only for RetroAchievements
  hardcore mode.

The LAN interface must be selected and a host/client session established
before game traffic is expected; the LAN protocol allows joining before
launching the ROM. End a LAN session both on explicit leave and before emulator
shutdown/replacement, before core cleanup destroys state used by the network
interface. Add the stop call in `AndroidEmulatorManager.stopEmulator()` and
ensure failed ROM/firmware startup paths also leave multiplayer cleanly.
Implement M2's active-session savestate restriction alongside the existing
`EmulatorViewModel` state-load/rewind guards; `EmulatorSession` may track that
policy, but its current RA-only state is not a multiplayer lifecycle hook.

Do not move host/join ownership into `EmulatorSession.startSession()` without
changing the launch design: that method is called on ROM/firmware launch,
whereas desktop LAN setup precedes ROM launch.

## 3. Core LAN API, Qt call sites, and threading

### Core API

`melonDS-android-lib/src/net/LAN.h` declares `melonDS::LAN : public MPInterface`.
Its LAN control/query API is:

```cpp
bool StartDiscovery();
void EndDiscovery();
bool StartHost(const char* player, int numplayers);
bool StartClient(const char* player, const char* host);
void EndSession();
std::map<u32, DiscoveryData> GetDiscoveryList();
std::vector<Player> GetPlayerList();
int GetNumPlayers();
int GetMaxPlayers();
void Process() override;
```

`LAN::DiscoveryData` contains `Magic`, `Version`, `Tick`, `SessionName`,
`NumPlayers`, `MaxPlayers`, and `Status`; `LAN::Player` contains `ID`, `Name`,
`Status`, `Address`, `IsLocalPlayer`, and `Ping`. `PlayerStatus` is
`Player_None`, `Player_Client`, `Player_Host`, `Player_Connecting`, or
`Player_Disconnected`.

`MPInterface.h` defines `MPInterface_LAN`, `MPInterface::Set(type)`,
`MPInterface::Get()`, and the abstract `Process()`, packet, and lifecycle
methods. `MPInterface::Set(MPInterface_LAN)` in `MPInterface.cpp` replaces the
global `Current` instance with a new `LAN`; switching back to
`MPInterface_Local` selects `LocalMP`.

The LAN port is not a parameter in `LAN.h`: `LAN.cpp` uses fixed
`kDiscoveryPort = 7063` and `kLANPort = 7064`. `LANStartHostDialog.ui` has
player name and player-count fields but no port field. `MPSettingsDialog.cpp`
configures only `MP.AudioMode` and `MP.RecvTimeout`; it is not a LAN settings
dialog. A user-editable port in M2 would therefore require a compatible core
API change, not just a preference.

### Qt host/join sequence

`LANDialog.cpp` uses `#define lan() ((LAN&)MPInterface::Get())`.

- `LANStartHostDialog` calls `setMPInterface(MPInterface_LAN)`, reads
  `LAN.PlayerName` and `LAN.HostNumPlayers`, and limits player count to 2–16.
  Its accepted `done()` validates the name, calls
  `lan().StartHost(player.c_str(), numplayers)`, opens `LANDialog`, and saves
  the settings. Cancel selects `MPInterface_Local`.
- `LANStartClientDialog` selects `MPInterface_LAN`, calls
  `lan().StartDiscovery()`, and refreshes discovery every second via
  `timerEvent()` → `doUpdateDiscoveryList()` → `GetDiscoveryList()`. A selected
  lobby's `u32` address is formatted as dotted IPv4 and passed to
  `StartClient()`. The direct-connect action also calls `EndDiscovery()` before
  `StartClient()` and restarts discovery on failure. On cancel it ends discovery
  and selects `MPInterface_Local`.
- Successful host/client setup opens `LANDialog`. That dialog polls
  `GetPlayerList()` and `GetMaxPlayers()` every second. Leaving calls
  `EndSession()` then selects `MPInterface_Local`.
- `LANStartHostDialog.ui` supplies the reference host controls and warns about
  low latency. The client dialog exposes lobby discovery and direct connect in
  `LANDialog.cpp`; the host settings are persisted under the two `LAN.*`
  configuration keys above.

### Threading implications for Android

Android starts `emulate()` on `emuThread` in `MelonDSAndroidJNI.cpp`.
`MelonDSAndroid::loop()` in `app/src/main/cpp/MelonDS.cpp` calls
`MPInterface::Get().Process()` before `instance->runFrame()`. The Android
platform's `Begin`, `End`, and packet methods in `PlatformAndroid.cpp` also
access `MPInterface::Get()` from core execution. Thus frame processing and
game packet I/O run on the emulator thread.

`LAN::GetDiscoveryList()` and `GetPlayerList()` return copies protected by
`DiscoveryMutex` and `PlayersMutex`. That does not make replacement of
`MPInterface::Current` safe: `MPInterface::Set()` destroys/replaces the global
instance without synchronization. Nor does it serialize the other `LAN`
operations with `Process()`. `LAN::StartClient()` performs a synchronous ENet
connect/handshake loop with a 5000 ms timeout; do not call it on Android's UI
thread. The Qt dialog calls are synchronous, but Android should not copy that
blocking behavior onto the UI thread.

M1 must serialize interface selection, LAN start/stop, and frame processing
against the same native interface lifetime. Route state-changing operations
through an emulator-owned command path or an equivalent lock/serialization
design, and avoid blocking the Android UI. Preserve the pre-ROM join sequence;
do not hold the emulator frame loop blocked on the client handshake if joining
while a game is already running.

## 4. Proposed M1/M2 file-by-file changes

The signatures below are proposed Kotlin-facing API, not existing methods.
Use direct JNI exports matching the current `MelonEmulator` naming convention.
Use the core's fixed LAN port for initial interoperability; expose a port
preference only if the core API is extended consistently.

### M1 — JNI surface and event/state bridge

| File | Change |
| --- | --- |
| `app/src/main/cpp/MelonDS.cpp` and `MelonDS.h` | Add the narrow native LAN-control/snapshot bridge and serialize mutations with `MelonDSAndroid::loop()`/`MPInterface::Get().Process()`. Keep actual networking calls on a safe worker/command path. |
| `app/src/main/cpp/MelonDSAndroidJNI.cpp` | Add JNI exports corresponding to the Kotlin declarations below; validate arguments and return operation success explicitly. Convert `LAN::DiscoveryData`/`LAN::Player` into Kotlin DTO arrays for snapshot getters. |
| `app/src/main/java/me/magnum/melonds/MelonEmulator.kt` | Add declarations: `external fun startLanHost(playerName: String, maxPlayers: Int): Boolean`; `external fun startLanClient(playerName: String, host: String): Boolean`; `external fun startLanDiscovery(): Boolean`; `external fun stopLanDiscovery()`; `external fun endLanSession()`; `external fun getLanDiscoveryList(): Array<LanLobby>`; `external fun getLanPlayerList(): Array<LanPlayer>`. The host string is an IPv4/hostname as accepted by `LAN::StartClient`; the Qt discovery flow resolves lobby addresses to dotted IPv4 first. |
| `app/src/main/java/me/magnum/melonds/impl/emulator/LanLobby.kt` (new) and `LanPlayer.kt` (new) | Define JNI-constructible immutable DTOs. `LanLobby` carries host IPv4, session name, current/max players, and idle/playing status. `LanPlayer` carries ID, name, `LAN::PlayerStatus`, address, ping, and local-player flag. |
| `app/src/main/cpp/EmulatorMessageQueueJNI.h/.cpp` and `app/src/main/java/me/magnum/melonds/impl/emulator/EmulatorEventType.kt` | Add matching bounded event IDs/payloads for LAN session-state changes and operation errors. Use event notifications for changes; fetch variable-length lobby/player collections with the snapshot methods rather than packing a list into the 128-byte event buffer. |
| `app/src/main/java/me/magnum/melonds/domain/model/emulator/EmulatorEvent.kt` and `EmulatorManager.kt` | Add typed multiplayer events and manager operations/flows so the UI does not call `MelonEmulator` directly. |
| `app/src/main/java/me/magnum/melonds/impl/emulator/AndroidEmulatorManager.kt` | Implement the manager surface, map new pipe events to typed events, perform discovery/player refreshes, stop LAN on explicit emulator stop and failed/replaced launches, and keep blocking connection setup off the UI dispatcher. |
| `app/src/main/cpp/AndroidMelonEventMessenger.h/.cpp` | Extend only if a LAN notification originates as a core event callback. Existing JNI-initiated operations can publish through `MelonDSAndroid::fireEmulatorEvent()` directly; keep event IDs and payload layout aligned with `EmulatorEventType.kt`. |

The proposed `EmulatorManager` surface mirrors the JNI operations but returns
Kotlin collections and flows:

```kotlin
suspend fun startLanHost(playerName: String, maxPlayers: Int): Boolean
suspend fun startLanClient(playerName: String, host: String): Boolean
fun startLanDiscovery(): Boolean
fun stopLanDiscovery()
fun endLanSession()
suspend fun getLanDiscoveryList(): List<LanLobby>
suspend fun getLanPlayerList(): List<LanPlayer>
val multiplayerEvents: Flow<MultiplayerEvent>
```

### M2 — Kotlin UI and settings

| File | Change |
| --- | --- |
| `app/src/main/java/me/magnum/melonds/domain/repositories/SettingsRepository.kt` and `impl/SharedPreferencesSettingsRepository.kt` | Add player-name and host-capacity settings, e.g. `fun getLanPlayerName(): String` and `fun getLanHostPlayerCount(): Int`. Default the name to the Android device name with a non-empty fallback. The core port remains fixed at 7064; do not persist a configurable port until the core API/protocol supports it. |
| `app/src/main/res/xml/pref_main.xml`, new `pref_multiplayer.xml`, new `ui/settings/fragments/MultiplayerPreferencesFragment.kt`, and `res/values/strings.xml` | Add a Multiplayer settings category and preferences for player name and host player count. The upstream API has no configurable port, so 7064 can be displayed as the current port; making it editable requires a compatible core/protocol change. |
| New `ui/multiplayer/MultiplayerScreen.kt` and `MultiplayerViewModel.kt` | Add Host, Join (discovery list plus refresh), Direct connect (host/IP with the current fixed port 7064), session/player status, and surfaced errors. Use the manager interface, call `StartClient` through its non-UI path, and refresh lobby/player snapshots following the Qt one-second polling behavior. |
| `app/src/main/java/me/magnum/melonds/ui/emulator/model/EmulatorUiEvent.kt`, `EmulatorViewModel.kt`, and `EmulatorActivity.kt` | Add a multiplayer navigation event/entry point and connect it to the new screen. Keep host/join available before ROM launch to match desktop sequence. Gate save/load/rewind actions while the LAN session is active. |
| `app/src/main/java/me/magnum/melonds/impl/emulator/EmulatorSession.kt` and `AndroidEmulatorManager.kt` | If tracking active LAN policy in `EmulatorSession`, add separate multiplayer state without conflating it with RA flags. Ensure stop/reset/relaunch clears the LAN state and native session. Document whether app backgrounding pauses or ends multiplayer; the current manager's pause/resume methods alone do not end it. |

The UI view model can expose `fun host(maxPlayers: Int)`,
`fun join(host: String)`, `fun startDiscovery()`, and `fun leave()`; collect
`multiplayerEvents` and refresh the corresponding snapshots to render current
state.

## Validation notes

No Gradle or Android build is run on this machine. Validate compilation in the
repository's Android CI; verify cross-play on device against desktop melonDS 1.1
with Mario Kart DS as described in `docs/PLAN.md`.
