# AGENTS.md — melonDS-android-multiplayer-implementation

## Project goal
Bring melonDS 1.x LAN multiplayer (`System → Multiplayer → Host/Join LAN game`, ENet-based)
to the Android port, interoperable with desktop melonDS 1.1+. Reference game: Mario Kart DS.

## Repo layout
- `app/` — Android frontend (Kotlin/Compose + JNI C++ under `app/src/main/cpp/`). Upstream: rafaelvcaetano/melonDS-android.
- `melonDS-android-lib/` — submodule: melonDS 1.1 core incl. the full multiplayer stack in `src/net/` (LAN.cpp, MPInterface.cpp, LocalMP.cpp, PacketDispatcher.cpp), built as static lib `net-utils`.
- Branches: `master` mirrors upstream — **never commit to it**. All work on `feature/lan-multiplayer`.

## Hard constraints
- **This machine cannot build Android artifacts** (aarch64, no Android SDK). Never run gradle locally.
  CI (`.github/workflows/android-build.yml`) is the build verifier and produces a debug APK artifact on every push.
- Do not modify the upstream `README.md`. Keep diffs minimal and focused on the feature; no drive-by reformatting.
- Commit convention: `feat(mp): ...`, `fix(mp): ...`, `docs(mp): ...`, `chore(ci): ...`.
- Never commit ROMs, keys, tokens, or secrets.

## Verified facts (do not re-derive)
- `app/CMakeLists.txt` already runs `add_subdirectory(${CORE-LIB}/src/net ./net-utils)` and links
  `net-utils` + vendored `enet` into `libmelonDS-android-frontend.so`. The multiplayer code is compiled in but unused.
- Frontend↔core messaging: `EmulatorMessageQueueJNI.cpp` / `AndroidMelonEventMessenger.cpp` (C++ side),
  mirrored Kotlin message queue — the established pattern for core→UI events and UI→core commands.
- Reference implementation for the host/join flow: Qt frontend in `melonDS-android-lib/src/frontend/qt_sdl/`
  (`MPSettingsDialog.cpp` + the LAN host/join call sites — find them, don't guess).
- Build config: compileSdk 37, minSdk 24, NDK 28.0.13004108, JVM 21, Kotlin 2.4.10, Gradle 9.7.1.
- `docs/INTEGRATION-MAP.md` (once present) is the authoritative file-by-file change list for M1/M2. Read it before coding.
- Threading model verified (2026-12-31, do not re-derive): Qt calls `StartHost/StartClient/StartDiscovery/EndDiscovery`
  from the UI thread while the emu thread pumps `MPInterface::Get().Process()` every loop iteration
  (qt_sdl/EmuThread.cpp:156). The Android emu loop ALREADY does the same pump (app/src/main/cpp/MelonDS.cpp:207-209).
  LAN shared state (Players/DiscoveryList) is mutex-guarded in the core (LAN.cpp PlayersMutex/DiscoveryMutex);
  the blocking `ProcessLAN(2)` path runs on the emu thread inside the emulated WiFi code — same as desktop, by design.
  Therefore M1 JNI calls map 1:1 onto the Qt dialog calls: `MPInterface::Set(MPInterface_LAN)` + `LAN::StartHost/
  StartClient/StartDiscovery/EndDiscovery/EndSession/GetDiscoveryList/GetPlayerList` (symbols verified in
  src/net/LAN.h:86-93). No extra core locking or worker threads are needed; do not redesign this.

## Testing reality
No on-device or desktop emulator here. Functional verification happens on the user's phone +
desktop melonDS 1.1 (Mario Kart DS). Agent-side verification = code review discipline + green CI build.
