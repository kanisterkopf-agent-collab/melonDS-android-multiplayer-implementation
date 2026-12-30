# RESEARCH — melonDS multiplayer landscape (verified 2026-12-27)

## Android port status
- rafaelvcaetano/melonDS-android README lists **Local Multiplayer under "Missing Features"**.
- No multiplayer UI/code in the app (tree scan: zero hits for "multiplayer" in Kotlin/XML).
- Issue #951 (2022): "You can't sadly, multiplayer is not added yet."
- Issue #1493 (2025): open feature request for LAN multiplayer on Android.
- Issue #1656 (2026-08), maintainer rafaelvcaetano: "melonDS removed the LAN implementation that
  made it possible in favour of a better one, so cloning the app won't work. Proper LAN support
  will come, eventually." — the old 0.9.x UDP-broadcast multiplayer is gone from the 1.x core.
- Wiki "Local multiplayer" page (stale, 0.9.x era): lobbies were *visible* over LAN but
  "attempting any kind of connection will most likely fail" (DS wireless timing vs Wi-Fi latency).

## Desktop melonDS 1.x (the target to interoperate with)
- melonDS 1.0 (2025-07) / 1.1 (2025-11). LAN support merged Aug 2024 (blog post id=209):
  - Host: `System → Multiplayer → Host LAN game` (player name, lobby).
  - Client: `System → Multiplayer → Join LAN game` (lobby list; direct-connect button fallback).
  - Connect first, then open the ROM on every machine.
  - Transport: ENet (reliable UDP). Discovery: LAN broadcast (same subnet required).
- Latency is the hard constraint (Arisotura): "Ethernet should work, but anything else may fail if
  the latency can get too high. In my experience, wifi has too much latency." Board threads confirm:
  25–180 ms ping → frequent "communication error" at join. Same-AP-over-Ethernet = best results.
- melonDS 0.9.5 (2022) uses the OLD UDP-broadcast protocol — **incompatible** with 1.x LAN. Don't mix.
- melonDS 1.x also ships `LocalMP` (same-machine instances) and in-progress `Netplay` — out of scope here.

## This repo's advantage
`app/CMakeLists.txt` already builds the whole stack:
```
add_subdirectory(${CORE-LIB}/src/net ./net-utils)          # LAN.cpp, MPInterface.cpp, ... compiled
target_link_libraries(melonDS-android-frontend android core net-utils oboe faad enet rcheevos EGL GLESv3)
```
ENet is vendored at `app/src/main/cpp/enet` (v1.3.15-47). The frontend library already contains
the LAN implementation — only JNI + Kotlin glue is missing.

## Links
- https://github.com/rafaelvcaetano/melonDS-android (app) / -lib (core submodule)
- https://github.com/rafaelvcaetano/melonDS-android/issues/1656 (maintainer status quote)
- https://github.com/rafaelvcaetano/melonDS-android/issues/1493 (feature request tracker)
- https://melonds.kuribo64.net/comments.php?id=209 (LAN merge announcement + how-to)
- https://melonds.kuribo64.net/board/thread.php?id=1951 (real-world latency reports)
