# PLAN — LAN multiplayer for melonDS-android

## Where things stand (verified 2026-12)
melonDS-android 2.x (this repo) uses the melonDS 1.1 core. The core's multiplayer stack
(`src/net/`) — including the ENet-based LAN host/join implementation and the vendored ENet
library — is **already compiled and linked** into the frontend shared library, but nothing
calls it: no JNI surface, no UI. The Android app therefore cannot host or join. Upstream
maintainer confirmed (issue #1656, Aug 2026) proper LAN support "will come, eventually" —
this project implements it.

## Milestones

### M0 — Build baseline (CI)
- GitHub Actions workflow building a debug APK on every push (upload artifact).
- Done when: CI green on `feature/lan-multiplayer` with zero feature changes (upstream code + scaffolding only).

### M1 — JNI surface (C++)
- Expose multiplayer session control to Kotlin via the existing JNI layer
  (`MelonDSAndroidJNI.cpp` / `MelonDSAndroidInterface.cpp`), following the app's existing
  patterns (`EmulatorMessageQueueJNI`, `AndroidMelonEventMessenger`) for events.
- Minimal API set: host-session-start, join-session(hostIp|lobbyId), leave-session,
  get-lobby-list (start/stop scan), session-state + error events, player list events.
- Player-name setting plumbed into emulator args/config.
- Must mirror the Qt frontend's call sequence exactly (see INTEGRATION-MAP.md for the mapped call sites).
- Done when: CI green; JNI methods callable from a debug APK (verified via adb in M3).

### M2 — Kotlin UI
- Settings → Multiplayer section: player name (default: Android device name), port (default: upstream's).
- Multiplayer screen: Host / Join (lobby list with refresh) / Direct connect (ip:port), status display.
- Lifecycle: session auto-ends on emulator stop; app backgrounding behavior documented; no savestates during active sessions (desktop parity).
- Done when: UI fully wired to JNI surface, compiles in CI.

### M3 — Cross-play verification (user in the loop)
- Android (host) ↔ desktop melonDS 1.1 (client) and reverse, Mario Kart DS.
- Known risk from upstream: Wi-Fi latency breaks sessions ("communication error").
  Test matrix: Wi-Fi↔Ethernet, USB-tethering (Ethernet-over-USB, preferred), hotspot.
- Done when: a full MKDS race completes Android-hosted and desktop-hosted.

### M4 — Hardening
- Error surfacing (timeout, version mismatch, no route), reconnect hints, latency warnings,
  lobby browser UX, release notes + wiki page in-repo.

## Non-goals
- Internet play / Nintendo WFC servers (separate upstream effort, Net_Slirp/pcap paths — out of scope).
- DS Download Play streaming of ROMs.

## Risks
1. **Latency** — the DS wireless protocol has strict timing; upstream reports Ethernet works, Wi-Fi marginal.
   Phones are Wi-Fi-only: USB tethering is the primary mitigation. If unusable over Wi-Fi, document clearly
   rather than shipping something that mostly fails.
2. **Threading** — the Qt frontend runs multiplayer networking on its own threads; the Android event loop
   differs. JNI thread attachment (AttachCurrentThread) must be handled correctly.
3. **Emulator lifecycle** — Android may pause/kill the process; multiplayer sessions do not survive pause.
