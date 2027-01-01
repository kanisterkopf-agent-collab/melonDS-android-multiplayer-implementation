# PROGRESS

## Status: M3 debugging — phone-side ENet sockets hard-fail; errno probes pushed

| Milestone | State | Notes |
|---|---|---|
| M0 CI baseline | **green** | runs 53016899945, 53019858215 |
| M1-prep integration map | done | `docs/INTEGRATION-MAP.md` (c2927338) |
| M1 JNI surface | **done, CI-validated** | 33eae6d5 + compile fix 0678b890 |
| M2 Kotlin UI | **done, CI-validated** | 45da3f47 (run 53019858215 green) |
| M3 cross-play tests | **debugging** | phone ENet sockets hard-fail; errno probes pushed |
| M4 hardening | in progress | pump fix (f89d9f8c) + diag rounds landed |

## Blockers
- Root cause of the phone-side UDP failure unknown → errno probes (CI13) will name it.

## Done
- [x] GitHub repo created by user (kanisterkopf-agent-collab/melonDS-android-multiplayer-implementation), public.
- [x] SSH key registered; auth via explicit `-i` (OpenSSH ignores $HOME for config); wired via `core.sshCommand`.
- [x] Pushed master (909647ba) + feature/lan-multiplayer (344121f6).
- [x] M1-prep integration map (c2927338) — reviewed, accepted.
- [x] M1 JNI surface (33eae6d5) — reviewed: verified-symbol-only API use, MPInterface::Set-replaces-instance
      handled, event pipe hardened (mutex + 128B bounds + EINTR-retried writev), ODR fix, lifecycle cleanup
      on failed launches.
- [x] CI brought green: gradlew exec bit (48897541), Kotlin daemon heap (9f160a68), MultiplayerEvent hoisted
      top-level (0678b890), flavored APK path glob (ca303498), nightly workflow neutralized (d1f41635).
- [x] First green build + APK artifact uploaded.
- [x] M2 LAN multiplayer UI/settings (45da3f47).
- [x] M4 native LAN pump for pre-launch sessions (f89d9f8c) — reviewed: pre-launch-only, try_to_lock,
      stop-under-mutex before emu thread start.
- [x] Lib submodule forked (personal-agent01-canister/melonDS-android-lib); diag round 2 inside-LAN
      logs (0d46f220 on fork/master); parent submodule repointed (e5e38c94). CI12 built it.

## Evidence (M3 debugging)
- Network exonerated: ping both ways; ncat UDP both ways on port 7099 (Termux↔Manjaro), 0% loss.
- Phone client join: `StartClient: service ret=-1` on the FIRST `enet_host_service` (0 ms elapsed) —
  a hard socket error, not a timeout. ENet 1.3.18 service order is send → receive → dispatch, so the
  -1 is a failed sendmsg (the Connect SYN) or recvmsg.
- Phone host: pump counts healthy, but ProcessLAN's `while (service() > 0)` silently swallowed -1;
  no incoming events ever logged → either the desktop's SYN never reaches the app or receive fails too.
- Discovery uses PLAIN UDP (7063): host beacons broadcast 1/s, client scans — results were unchecked
  until now.

## In flight
- [ ] Diag round 3 (this commit): LANProbeSocket in LAN.cpp — errno right after service==-1 plus direct
      poll/recvfrom/recvmsg/sendto probes on the same fd; beacon sendto result log (5 s cadence); scan
      heartbeat; select()==-1 blocking-recvfrom fix. Awaiting user logcat + laptop tcpdump round.

## Log
- 2026-12-27: repo cloned from upstream (909647ba) with submodules; scaffolding committed on `feature/lan-multiplayer`.
- 2026-12-30: pushed both branches; NPCDev permission fix verified (--allow-all needed for ACP tool use).
- 2026-12-31: M1 delivered+reviewed; CI debugging — first green build (run 53016899945); M2 dispatched.
- 2026-12-31: M2 delivered (45da3f47), reviewed, CI green (run 53019858215).
- 2027-01-01: M4 pump fix (f89d9f8c) + CI9; diag round 2 (c221fe2e + lib 0d46f220) + CI12.
- 2027-01-01: user logcat → instant `service ret=-1`; vendored enet = stock 1.3.18 (submodule).
  Diag round 3: syscall-level probes in LAN.cpp (this push).
