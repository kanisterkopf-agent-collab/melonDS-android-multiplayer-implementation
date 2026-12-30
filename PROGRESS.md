# PROGRESS

## Status: M1-prep in progress

| Milestone | State | Notes |
|---|---|---|
| M0 CI baseline | workflow written, untested | first push will validate |
| M1-prep integration map | assigned to NPCDev | → docs/INTEGRATION-MAP.md |
| M1 JNI surface | blocked on map | |
| M2 Kotlin UI | blocked on M1 | |
| M3 cross-play tests | needs user devices | |
| M4 hardening | | |

## Blockers
- (none blocking coding) — reading CI logs needs a public repo or a PAT.

## Done
- [x] GitHub repo created by user (kanisterkopf-agent-collab/melonDS-android-multiplayer-implementation).
- [x] SSH key registered (account key "Rocky | Hermes-personal-agent01", fingerprint E0LE/o3oM/...).
      Auth fix: OpenSSH expands `~`/config path via passwd home, not $HOME — use explicit
      `ssh -i <abs path>`; wired repo-wide via `git config core.sshCommand`.
- [x] Pushed master (909647ba) + feature/lan-multiplayer (344121f6); CI triggered on first push.

## In flight
- [ ] M1-prep: NPCDev writing docs/INTEGRATION-MAP.md (tmux session npcdev-m1, fusion+allow-all).
- [ ] M0: first CI run result unverified.

## Log
- 2026-12-27: repo cloned from upstream (909647ba) with submodules; scaffolding committed on `feature/lan-multiplayer`.
- 2026-12-30: pushed both branches; NPCDev permission fix verified (--allow-all needed for ACP tool use).
