# PROGRESS

## Status: M3 debugging — phone app's outbound UDP blocked (EPERM); setup-level, not code

| Milestone | State | Notes |
|---|---|---|
| M0 CI baseline | **green** | runs 53016899945, 53019858215 |
| M1-prep integration map | done | `docs/INTEGRATION-MAP.md` (c2927338) |
| M1 JNI surface | **done, CI-validated** | 33eae6d5 + compile fix 0678b890 |
| M2 Kotlin UI | **done, CI-validated** | 45da3f47 (run 53019858215 green) |
| M3 cross-play tests | **debugging** | phone ENet sockets hard-fail; errno probes pushed |
| M4 hardening | in progress | pump fix (f89d9f8c) + diag rounds landed |

## Blockers
- Phone-side: the melonDS app cannot send UDP (beacon sendto → EPERM errno 1; join SYN never leaves the
  phone). Likely pangolin/VPN capture or OEM per-app network policy. User disabling VPNs next.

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
- **Beacon `sendto` → errno=1 (EPERM) every time** — the app cannot even send a broadcast packet.
- **Loopback probe: `sendto` to 127.0.0.1 SUCCEEDS** while 192.168.1.40 / broadcasts → EPERM, and `recv` is
  healthy → the denial is **destination-scoped egress policy for uid 10376** (app-specific, not VPN-wide).
  Loopback bypasses the egress hook; real-network egress is rejected. Suspects: per-app Wi-Fi/data deny
  (OEM manager or Data Saver on a metered-flagged Wi-Fi) or the UID missing the INTERNET bit in netd's
  map. appuid=10376 (from logcat); installed package id needs `pm list packages` confirmation — the
  debug suffix is `.dev` (`me.magnum.melonds.dev`), but both package greps came back empty on the phone,
  so the installed APK may be the nightly variant.
- **tcpdump on the laptop: zero packets from the phone** during both directions' attempts; the desktop's
  own ENet/discovery side is alive (7063 beacons, 80 B, ~1/s).
- Phone client join this round: full 5 s timeout (`service ret=0`, no error) — the SYN never reached the
  laptop. Earlier rounds showed instant `ret=-1` (hard failure) — same family of cause, different
  per-round VPN state.
- **Desktop direct-connect targeted 32.98.228.73:7064 (public IP)** — wrong address for the LAN test;
  must be the phone's real 192.168.1.x Wi-Fi IP.
- melonDS desktop refuses multi-instance + LAN, so the desktop↔desktop control test is unavailable.

## In flight
- [ ] User: disable pangolin/VPN (check Always-on + "block connections without VPN", per-app VPN lists,
      firewall/adblock apps, OEM per-app Wi-Fi permission). Instant check: host a session, look for
      `beacon sent=... errno=0 (ok)` in logcat — EPERM gone = outbound fixed.
- [ ] User: use the phone's real 192.168.1.x IP in the desktop's direct connect (Settings → About → Status).
- [ ] Directed-broadcast fallback for the beacon shipped (lib, this commit) for policies that block only
      255.255.255.255.

## Log
- 2026-12-27: repo cloned from upstream (909647ba) with submodules; scaffolding committed on `feature/lan-multiplayer`.
- 2026-12-30: pushed both branches; NPCDev permission fix verified (--allow-all needed for ACP tool use).
- 2026-12-31: M1 delivered+reviewed; CI debugging — first green build (run 53016899945); M2 dispatched.
- 2026-12-31: M2 delivered (45da3f47), reviewed, CI green (run 53019858215).
- 2027-01-01: M4 pump fix (f89d9f8c) + CI9; diag round 2 (c221fe2e + lib 0d46f220) + CI12.
- 2027-01-01: user logcat → instant `service ret=-1`; vendored enet = stock 1.3.18 (submodule).
  Diag round 3: syscall-level probes in LAN.cpp (this push).
- 2027-01-01: diag round 4 logcat+tcpdump (CI13): beacon EPERM, no phone packets on the wire, desktop
  tried a public IP. Outbound blocked at app level. Directed-broadcast fallback added; setup fix pending.
