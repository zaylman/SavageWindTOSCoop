# Architecture & Design Decisions Log

This file records the key engineering decisions, trade-offs, and invariants for the 6-player Trial of the Sword co-op mod so future contributors and AI agents understand *why* things are built this way and avoid regressions.

---

### D1. Build on `Jaumjvrs/SavageWind-Coop` instead of `Revivedx/SavageWindRecomp` directly
* **Context:** The target LAN party is ~1 week away. `SavageWindRecomp` is single-player only, while `SavageWind-Coop` (v0.7.9) is an MIT-licensed fork of `SavageWindRecomp` already updated for Savage Wind `0.7.3-beta.1` with 2–8 player UDP networking, avatars, enemy/boss sync, revives, PvP, and split-screen.
* **Decision:** Fork/modify `SavageWind-Coop` v0.7.9 rather than writing multiplayer from scratch.
* **Consequence:** Massive time savings; we only had to implement Trial-specific mechanics, `AocField` support, 6-player PvP, scoreboard HUD, and `.nup` overlay compatibility.

### D2. Never touch `GAMELIB_SRCS` (preserve stock `swgame.so` / `swgame.dll` ABI)
* **Context:** Recompiling the statically lifted BotW binary (`make gen` -> `swgame.so` / `swgame.dll`) takes 10–15 minutes per PC and forces every player to rebuild their game library.
* **Decision:** Confine all edits strictly to `runtime/` and `Co-op/`. Keep `GAMELIB_ID` identical to stock Savage Wind `0.7.3-beta.1` (`ca2247b5452fb5a4` on Linux x86-64).
* **Invariant:** Any future agent must NOT modify `tools/gen.py`, `tools/patches.py`, `tools/game_sites.py`, or `runtime/cpu.h` unless absolutely unavoidable — doing so breaks drop-in compatibility with every friend's installed Savage Wind `0.7.3-beta.1`.

### D3. Keep `COOP_VERSION = 129` with additive reliable events (`COOP_EV_TRIAL = 60`, `COOP_EV_SCORE = 61`)
* **Context:** `coop_net.c` already broadcasts and relays arbitrary reliable events (`<= COOP_EVENT_DATA` = 116 bytes) across all connected players, and upstream `SavageWind-Coop` itself added `COOP_EV_DRAGON` (57), `COOP_EV_FOODBUFF` (58), and `COOP_EV_UPGRADES_OPT` (59) without bumping `COOP_VERSION` past 129.
* **Decision:** Add `COOP_EV_TRIAL` (`60`, 40 B) and `COOP_EV_SCORE` (`61`, 28 B) on protocol 129 with strict payload validators (`coop_trial_ev_ok`, `coop_score_ev_ok`).
* **Trade-off:** All 6 LAN PCs still need our custom build to participate in Trial warps/scoreboard/spectate, but existing `test_coop_net.c` protocol tests remain 100% compatible with zero churn.

### D4. Treat `AocField` as a single unified area in `local_area()`
* **Context:** BotW stores all 51+ Trial of the Sword rooms inside `AocField` across map sections (`A-1`, `A-2`, `A-3`, `B-1`, `B-2`, `B-3`, `B-5`), spaced ~250–300 m apart. Previously `local_area()` only collapsed `"MainField"`, formatting everything else as `"type/name"`.
* **Decision:** Collapse `"AocField"` to `"AocField"` in `runtime/coop/avatar.inc` (just like `"MainField"`), and guard `strchr(area, '/')` in `runtime/coop/gate.inc` so `"AocField"` never dereferences `NULL + 1`.
* **Why it works cleanly:** `multi_pick()`'s `MULTI_DRAW_M = 250 m` naturally draws only teammates in the same Trial room while keeping all players in `AocField` able to sync enemies, revives, warps, and status even if a room sits near a section line.

### D5. Extract `AocField` floor coordinates dynamically on each player's PC (`coop_trial_floors.txt`)
* **Context:** `AGENTS.md` strictly forbids committing Nintendo game data or coordinates to the repository.
* **Decision:** Mirror `tpbuddy.inc`'s existing `coop_warp_points.txt` pattern: `Co-op/build_overlay.py` reads `Map/AocField/Static.smubin` from each player's own game files (unpacked or `.nup`) and writes `<overlay>/coop_trial_floors.txt` (`<sec> <PosName> <x> <y> <z>`).
* **Fallback:** The 3 course entry warp names (`A-1 Entrance_1`, `A-1 Air_2`, `B-2 Night_1`) are standard BotW warp target identifiers so Quick-Launch works even if the floor table is absent, while `coop_trial_floors.txt` enables automatic room detection across all 52 `StartPos` locations.

### D6. Per-player loot in `AocField` (suppress flag-sharing and `sharedinv` inside Trials)
* **Context:** Trial of the Sword rooms are balanced for 1 Link's weapon durability, arrows, and food. Sharing chests/pickups across 6 players would starve the squad immediately, and `sharedinv` would conflict with Trial pouch stripping.
* **Decision:** While `trial_mode_active()` and in `AocField`, skip `walk_actors(..., named_seen, ...)` in `gate.inc` and return `false` from `shared_inv_on()` in `sharedinv.inc`.
* **Consequence:** Every player gets their own weapons, arrows, chests, and food on every floor, while enemies, bosses, physics, runes, fire, and floor warps remain fully shared.

### D7. Downed -> Spectate (`DN_SPECTATE`) -> Next-Floor Respawn -> Team Wipe
* **Context:** Vanilla Game Over inside `AocField` immediately ejects the dying player back to Korok Forest, breaking a 6-player run if one player bleeds out or falls into lava/void.
* **Decision:** Add `DN_SPECTATE` to `runtime/coop/downed.inc` (guarded by `#ifdef COOP_TRIAL_HOOKS` so standalone `tests/test_coop_downed*.c` continue compiling unchanged).
  * Land deaths with ≥1 alive teammate get the standard 30 s revive window (`DN_DOWN`).
  * Bleed-out or unrevivable deaths (`Demo048_0` pit/abyss, lava, drowning) transition to `DN_SPECTATE`, holding `Demo006_0`/`Demo048_0` suppressed (`mgr+0x1d12b = 1`) and relocating lava/abyss victims to a safe spot near an alive teammate.
  * Advancing floors (`COOP_TRIAL_FLOOR`) stands all `DN_DOWN`/`DN_SPECTATE` players up on the new floor (see D12).
  * Host monitors squad alive count; `0` alive for 1.5 s triggers `COOP_TRIAL_WIPE`, which cleanly resets and warps everyone back to Floor 1 after a 3 s banner.

### D8. Extra Enemies room-clear gate via `Demo204_*` event abort
* **Context:** BotW's room-clear exit portals are wired via map `LinkTagAnd` nodes solely to placed map enemies. Run-time extra enemies spawned by `extraenemies_frame()` are not connected to those map links, so the portal would open early.
* **Decision:** Enable `extraenemies_frame()` in `AocField` (adding Wizzrobes, Octoroks, and Guardian Scouts), count alive extra enemies within 115 m of the room `StartPos`, and abort `Demo204_*` via `A_EV_ABORT` whenever `extra_left > 0`, displaying a HUD warning banner.
* **Playtest result (2026-12-30):** no rapid re-trigger while blocked, for the host or the guest, so no nudge away from the pad was needed.

### D9. Extend PvP melee to all remote players (`rav[]`) + optional Lethal Friendly Fire
* **Context:** Upstream `pvp_melee()` only checked `rp->avatar.actor` (Player 2), ignoring players 3–6, and clamped all friendly-fire damage to leave ≥1 quarter-heart.
* **Decision:** Refactor `pvp_melee` to `pvp_melee_one()` with per-player swing state `pvp_per[COOP_MAX_PLAYERS]` and loop over all `rav[]` in `pvp_frame()`. Add host-synced `coop_pvp_lethal` (off by default) so friendly fire can optionally down teammates into the revive window for LAN chaos.

### D10. Direct `.nup` reading in `Co-op/` (Linux & Windows)
* **Context:** Savage Wind `0.7.3-beta.1` plays directly from a `.nup` container (`extracted/nup.txt`) instead of unpacked `extracted/romfs/`, which caused upstream `build_overlay.py`, `setup_coop.sh`, `play_coop.sh`, and Windows `coop_launcher.c` to fail with `Pack/TitleBG.pack` not found.
* **Decision:** Implement `Co-op/nup_reader.py` (minimal read-only NUP v1 parser using `zstandard`, matching `runtime/nup.c` package kind ordering: base 0 -> update 1 -> DLC ≥2) with an on-demand extraction cache (`<overlay>/.nup_cache`), and update both Linux scripts and Windows `coop_launcher.c` to accept `extracted/nup.txt`.
* **Python 3.14 note (Linux):** `oead==1.3.0` ships wheels up to Python 3.12/3.13; `setup_coop.sh` now probes `python3.12`/`3.13`/`3.11` (and `~/.local/share/uv/python/cpython-3.12*`) before falling back to system `python3`.

### D11. Windows + Linux AppImage distribution via GitHub Actions
* **Context:** The local dev host is Linux x86-64 without a MinGW-w64 cross-compiler, while the LAN group has a mix of Windows and Linux PCs.
* **Decision:** Keep all C/C++ strictly portable across Windows and Linux, host the fork at `https://github.com/zaylman/SavageWindTOSCoop.git`, and run `.github/workflows/build-trial-release.yml` on GitHub Actions to build all four release files reproducibly (and automatically publish them as GitHub Release assets on `v*` tags or manual `workflow_dispatch` with `release_tag`):
  * Windows x86-64 all-in-one standalone `SavageWind-TOS-Coop-windows-standalone.zip` (`make dist DIST_PGO= DIST_LTO=` with LGPL FFmpeg 9.0.2, `swgen/`, slim `zig/`, and `Co-op/` pre-installed inside `Savage Wind/Co-op/`)
  * Windows x86-64 drop-in add-on `SavageWind-Coop.zip` (`GAMELIB_ID = 9c2e5aa9f08d79f1`, compat `647bb69a3a6f67b4`) reusing the same `RELEASE=1` LGPL-FFmpeg `savagewind.exe` via `SW_EXE=... bash Co-op/build_coop.sh`; `Co-op/launcher/coop_launcher.c` updated to `SAVAGEWIND_NEEDED = 0.7.3-beta.1` and `UPDATER_API_URL = zaylman/SavageWindTOSCoop/releases/latest` so Windows auto-updates never overwrite the Trial build with upstream
  * Linux x86-64 AppImage (`Savage_Wind-0.7.3-beta.1-x86_64.AppImage`, `GAMELIB_ID = ca2247b5452fb5a4`, compat `5f94516cd2ee9308`) via Ubuntu 22.04 `Containerfile` + `tools/linux/package.sh` (with `chmod +x` on upstream `tools/**/*.sh` scripts stored as `0644` in git)
  * Linux x86-64 Co-op bundle (`SavageWind-Coop-linux-x86_64.tar.gz` via `Co-op/package_linux.sh`, including frozen `overlay-builder` with `nup_reader` + `zstandard`)

### D12. Stand a player up before a warp instead of only refilling hearts
* **Context:** `trial_force_revive_for_warp()` restored life and warped at once. The game was still in its dead state, went on to its Game Over (`Demo006_0`), and the warp was lost.
* **Decision:** `trial_ready_to_warp()` gets the player up the way a teammate's revive does (`dn_stand_up`). The warp stays pending until the player is `DN_ALIVE`.
* **Also:** a player who is down answers a shared cutscene at once ("our Link is down"), so the others don't wait 10 s at each cleared room.

### D13. Clear room flags by name when a run starts again
* **Context:** The game resets the Trial by loading the save from before it. Our restart only warps, so flags for killed enemies, taken weapons and opened chests stayed on, and the shared damage totals killed enemies again as they appeared.
* **Decision:** `build_overlay.py` writes the names of the rooms' objects from each player's own files to `coop_trial_flags.txt` (nothing from the game is committed, as in D5). `trial_rooms_as_new()` clears those flags and forgets the damage totals.
* **Why a list:** the game's flag table only stores CRCs of names, so `AocField_*` flags can't be found by prefix.
* **Consequence:** the overlay version changed, so everyone's overlay is rebuilt once.

### D14. Late joiners get the same start, and every Trial warp unlocks the paraglider
* **Context:** Only the Trial start prepared players. A guest pulled in later by a floor sync kept their own hearts and pouch. On an early save it was worse: without the paraglider (`IsGet_PlayerStole2`) the game ends the run of anyone off the Great Plateau (`Demo048_0`), so the guest was thrown out and died.
* **Decision:** A warp from outside `AocField` runs `trial_prepare_player()` with `late = true`, which keeps the squad's damage totals. `trial_exec_warp()` always sets the paraglider flag.
* **Trade-off:** the paraglider is unlocked even with fair stats off, and it can end up in the player's save. Without it the Trial can't be played from an early save.

### D15. Send enemies beyond the first 16 in extra packets of the same layout
* **Context:** An enemy packet holds 16 entries. With two players the rest were never sent, and an enemy the guest never hears of doesn't exist for them: the host had 24 and the guest 18.
* **Options:** a bigger packet would change the wire layout (a new protocol version) and is already at the usual datagram size. Rotating all enemies through one packet would slow down the nearest ones.
* **Decision:** Keep the first packet as it was (the 16 most important, every send) and add up to two more per send, in turns, for the rest. Guests do the same towards the host. The limit is 64 entries per player.
* **Consequence:** protocol 129 is unchanged. Up to about 60 KB/s more upload per guest, only with more than 16 entries. Up to 48 enemies are all updated on every send.

### D16. Release from a `v*` tag
* **Context:** Pushes to `main` only build. Release files are published only for a `v*` tag, or a manual run with `release_tag`. The Windows updater compares its version with the latest release.
* **Decision:** For each release, change `Co-op/VERSION`, add a `Co-op/CHANGELOG.md` entry, and push a tag with the same number. The release job runs only if both the Windows and the Linux build succeed.
