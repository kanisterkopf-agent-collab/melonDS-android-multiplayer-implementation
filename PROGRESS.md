# PROGRESS

## Status: M2 done — M3 (on-device cross-play) needs the user

| Milestone | State | Notes |
|---|---|---|
| M0 CI baseline | **green** | runs 53016899945, 53019858215 |
| M1-prep integration map | done | `docs/INTEGRATION-MAP.md` (c2927338) |
| M1 JNI surface | **done, CI-validated** | 33eae6d5 + compile fix 0678b890 |
| M2 Kotlin UI | **done, CI-validated** | 45da3f47 (run 53019858215 green) |
| M3 cross-play tests | **blocked on user devices** | see docs/PLAN.md testing recipe |
| M4 hardening | after M3 findings | |

## Blockers
- (none blocking coding)

## Done
- [x] GitHub repo created by user (kanisterkopf-agent-collab/melonDS-android-multiplayer-implementation), public.
- [x] SSH key registered; auth via explicit `-i` (OpenSSH ignores $HOME for config); wired via `core.sshCommand`.
- [x] Pushed master (909647ba) + feature/lan-multiplayer (344121f6).
- [x] M1-prep integration map (c2927338) — reviewed, accepted.
- [x] M1 JNI surface (33eae6d5) — reviewed: verified-symbol-only API use, MPInterface::Set-replaces-instance
      handled, event pipe hardened (mutex + 128B bounds + EINTR-retried writev), ODR fix, lifecycle cleanup
      on failed launches.
- [x] CI brought green: gradlew exec bit (48897541), Kotlin daemon heap 1536m→4096m + kotlin.daemon.jvmargs
      (9f160a68), MultiplayerEvent hoisted top-level (0678b890), flavored APK path glob (ca303498).
- [x] First green build + APK artifact uploaded.

## In flight
- [ ] M3 on-device cross-play (user: install CI APK; desktop melonDS 1.1 same network; Mario Kart DS).

## Log
- 2026-12-27: repo cloned from upstream (909647ba) with submodules; scaffolding committed on `feature/lan-multiplayer`.
- 2026-12-30: pushed both branches; NPCDev permission fix verified (--allow-all needed for ACP tool use).
- 2026-12-31: M1 delivered+reviewed; CI debugging (OOM, hoist, APK glob) — first green build (run 53016899945);
  M2 dispatched.
- 2026-12-31: M2 delivered (45da3f47), reviewed, CI green (run 53019858215). All code milestones validated;
  remaining work is on-device cross-play (M3).
