# Breath of the Wild — 6-Player Trial of the Sword Co-op Specification

## 1. Overview & Goal

This project modifies **[SavageWind-Coop](https://github.com/Jaumjvrs/SavageWind-Coop)** (v0.7.9, built on **Savage Wind `0.7.3-beta.1`**, BotW Switch `1.9.0` + DLC `3.0`) to deliver a polished, LAN-ready **2–6+ player (up to 8) multiplayer Trial of the Sword** mode supporting mixed **Linux (x86-64)** and **Windows (x86-64)** PCs, as well as local split-screen.

All changes live exclusively in the runtime (`runtime/`) and Co-op overlay/packaging tooling (`Co-op/`, `tests/`, `.github/workflows/`). The lifted game library (`swgame.so` / `swgame.dll`) and `GAMELIB_SRCS` are **untouched**, preserving 100% ABI compatibility (`GAMELIB_ID = ca2247b5452fb5a4` on Linux x86-64) with stock Savage Wind `0.7.3-beta.1` installs.

---

## 2. Requirements & Feature Summary

| Area | Specification |
|---|---|
| **Player Count & Platforms** | Up to 6 players (protocol supports up to 8) across mixed **Windows** and **Linux** PCs on LAN/online, plus optional local split-screen. |
| **Quick-Launch (No Late-Game Save Needed)** | Host can launch **Beginning (Course 1)**, **Middle (Course 2)**, or **Final (Course 3)** Trials for the entire squad from **Co-op > Trial** (or `coop trial start <1\|2\|3>`). Each player's pouch is stripped of non-key items (keeping `Obj_*`, Paraglider, Sheikah Slate), Trial GDT vars are set (`100enemy_CurrentCourse`, `100enemy_Now_Floor_Number = 1`, `100enemy_Finish = 0`), optional fair stats ensure base runes/Paraglider and ≥13 hearts + 2 stamina wheels, and everyone warps straight to Floor 1 (`Entrance_1`, `Air_2`, or `Night_1`). Worn armor is removed too. `100enemy_CurrentCourse` counts from 0 (course 1 is stored as `0`). |
| **Late Join** | A player pulled in by a floor sync from outside `AocField` gets the same preparation as at the start (`trial_prepare_player(..., late = true)`): pouch strip, fair stats and room flags. The squad's damage totals are kept, so enemies already dead stay dead. The paraglider flag is set before every Trial warp. |
| **Reruns** | A team wipe or a new start clears the player's `AocField_*` flags (killed, taken, opened) listed in `<overlay>/coop_trial_flags.txt` and forgets the shared damage totals, so rooms are as new. |
| **Synced Floor Transitions** | All 52 `AocField` `StartPos` entries are extracted locally on each PC into `<overlay>/coop_trial_floors.txt`. When any player advances to a new floor via the room exit portal, `COOP_EV_TRIAL` (`COOP_TRIAL_FLOOR`) pulls every other player to `AocField/<sec>` + `<PosName>`, reviving downed/spectating teammates onto the new floor. Host also has a manual **Sync squad to my floor** button. |
| **Deaths, Revives & Team Wipe** | On land death while teammates are alive: **30 s revive window** (hold `A` next to body to revive with 3 hearts). On revive-window timeout, lava/abyss (`Demo048_0`), or drowning while teammates remain alive: player enters **`DN_SPECTATE`** (Game Over suppressed; lava/void victims relocated beside an alive teammate) and **respawns alive on the next floor**. Only when **all players** in `AocField` are down/eliminated (`alive == 0` for 1.5 s) does the host broadcast `COOP_TRIAL_WIPE`, showing a 3 s banner and restarting the whole squad cleanly at Floor 1. |
| **Per-Player Loot** | Inside `AocField` with Trial mode enabled, pickup/chest world-flag sharing (`gate.inc`) and global shared inventory (`sharedinv.inc`) are suppressed so every player can open chests and pick up weapons, bows, shields, arrows, and food independently on every floor. |
| **6-Player Difficulty Scaling** | Host's **Enemy life** (`+0%` to `+400%` per extra player) and **Extra enemies** (`x2`–`x4`) both operate inside `AocField` (including Bokoblins, Moblins, Lizalfos, Chuchus, Keese, Wizzrobes, Octoroks, and Guardian Scouts). Up to `COOP_ENEMY_LOCAL_MAX` (64) enemies are shared per player. While any spawned extra enemy in the current room is alive (`extra_left > 0`), stepping into the exit portal (`Demo204_*`) is aborted via `A_EV_ABORT` with a HUD warning until all extra enemies are defeated. |
| **Friendly Fire (PvP Chaos)** | Melee friendly fire (`pvp.inc`) checks **all remote avatars in `rav[]`** (2–8 players, not just Player 2). Host has both **Player damage** (existing toggle) and **Lethal friendly fire** (`coop_pvp_lethal`, synced via `COOP_TRIAL_OPT`), allowing friendly fire to down teammates into the 30 s revive window. |
| **Live LAN Scoreboard & Trial HUD** | Native ImGui overlay in `runtime/ui/menu.mm` (`coop_trial_draw`) renders: (1) center-top status banners (floor advance, portal blocked, eliminated, team wipe, victory), and (2) top-right Trial status header (Course, Floor #, Alive/Total, Foes Left) + sorted leaderboard (`Kills`, `Rev`, `Down`, `Dmg`, `Status`) synced via `COOP_EV_SCORE`. |
| **Direct `.nup` Overlay Support** | `Co-op/nup_reader.py`, `Co-op/build_overlay.py`, `Co-op/setup_coop.sh`, `Co-op/play_coop.sh`, and Windows `Co-op/launcher/coop_launcher.c` support Savage Wind `0.7.3-beta.1` `.nup` containers (`extracted/nup.txt`) directly without unpacking 16 GB of RomFS files. |

---

## 3. Architecture & File Map

### Core Runtime (`runtime/`)
* **[runtime/coop_trial.h](runtime/coop_trial.h)**: Thread-safe HUD snapshot (`CoopTrialHud`, `CoopTrialScoreRow`) and menu/CLI request APIs (`coop_trial_request_start`, `coop_trial_request_sync_floor`, `coop_trial_request_reset_scores`, `coop_trial_hud`, `coop_trial_in_aocfield`, `coop_trial_pvp_lethal_active`).
* **[runtime/coop/trial.inc](runtime/coop/trial.inc)**: Main Trial of the Sword runtime module (included at the end of `runtime/coop.c`, ticked each game frame in `rt_coop_game_frame()`):
  * Loads `<SAVAGEWIND_ROMFS_OVERLAY>/coop_trial_floors.txt`, and clears the flags in `coop_trial_flags.txt` when a run starts (`trial_rooms_as_new`).
  * Stands a downed or spectating player up before any warp (`trial_ready_to_warp`); the warp waits until the player is up.
  * Handles quick-launch pouch strip & GDT/stat setup (`trial_prepare_player`, `trial_strip_pouch`).
  * Detects room transitions, broadcasts/executes synced floor warps (`trial_exec_warp`), gates `Demo204_*` exit portals while extra enemies remain alive.
  * Tracks squad alive/downed/spectating counts and runs host-authoritative Team Wipe detection & Floor 1 auto-restart.
  * Aggregates and broadcasts per-player scoreboard counters (`COOP_EV_SCORE`) and publishes seqlock-protected `CoopTrialHud` snapshots.
* **[runtime/coop_net.h](runtime/coop_net.h) / [runtime/coop_net.c](runtime/coop_net.c)**:
  * Protocol remains **`COOP_VERSION 129`** (backwards-compatible additive reliable events, following the existing pattern of `COOP_EV_DRAGON` 57 / `COOP_EV_FOODBUFF` 58 / `COOP_EV_UPGRADES_OPT` 59).
  * `COOP_EV_TRIAL` (`60`, `CoopTrialEv`, 40 bytes) + `coop_trial_ev_ok()`.
  * `COOP_EV_SCORE` (`61`, `CoopScoreEv`, 28 bytes) + `coop_score_ev_ok()`.
  * Enemies: the 16 most important (`COOP_ENEMY_MAX`) go in every enemy packet. The rest follow in up to `COOP_ENEMY_MORE` (2) further packets of the same layout per send, in turns (`enemies_more`). Sends are every 50 ms, so this adds up to about 60 KB/s per guest, and only with more than 16 entries.
* **[runtime/coop/avatar.inc](runtime/coop/avatar.inc)**: `local_area()` collapses `AocField/<sec>` to `"AocField"` (like `"MainField"`).
* **[runtime/coop/gate.inc](runtime/coop/gate.inc)**: Dispatches `COOP_EV_TRIAL` / `COOP_EV_SCORE`; handles `"AocField"` safely without `strchr(area, '/')` null deref; skips `AocField` item/chest flag sharing when Trial mode is active.
* **[runtime/coop/sharedinv.inc](runtime/coop/sharedinv.inc)**: Suppresses `shared_inv_on()` while in `AocField` with Trial mode active.
* **[runtime/coop/downed.inc](runtime/coop/downed.inc)**: Adds `DN_SPECTATE` phase and `#ifdef COOP_TRIAL_HOOKS` Trial revive/spectate/scoreboard hooks (leaving standalone `test_coop_downed*` unit tests unbroken).
* **[runtime/coop/enemies_frame.inc](runtime/coop/enemies_frame.inc)**: Enables `extraenemies_frame()` in `AocField`, expands `extraenemy_kind()` in `AocField`, and hooks `trial_note_damage()` / `trial_note_kill()` on local enemy damage & kills.
* **[runtime/coop/pvp.inc](runtime/coop/pvp.inc)**: Extends `pvp_melee` (`pvp_melee_one`) to iterate over all remote avatars in `rav[]` with per-player swing tracking `pvp_per[COOP_MAX_PLAYERS]`; wires `trial_pvp_lethal_on()` into `player_hit()` and increments `trial_note_pvp_hit()`.
* **[runtime/coop/commands.inc](runtime/coop/commands.inc)**: Dev/CLI commands `coop trial start <1|2|3>`, `coop trial sync`, `coop trial reset`, `coop trial status`.
* **[runtime/settings.h](runtime/settings.h) / [runtime/settings.c](runtime/settings.c) / [runtime/control_settings.c](runtime/control_settings.c)**: Persisted settings `coop_trial_mode`, `coop_trial_scoreboard`, `coop_trial_fair_stats`, `coop_pvp_lethal`.
* **[runtime/coop_switches.def](runtime/coop_switches.def)**: `SW_ON(TRIAL)` (`SAVAGEWIND_COOP_TRIAL=0` master off switch).

### UI & HUD (`runtime/ui/`)
* **[runtime/ui/coop_menu.h](runtime/ui/coop_menu.h) / [runtime/ui/coop_menu.mm](runtime/ui/coop_menu.mm)**: Adds `COOP_PAGE_TRIAL` and the **`Trial`** tab (`CT_TRIAL`) in the Co-op menu with quick-launch buttons, floor sync, Trial rules, scoreboard mode, enemy scaling shortcuts, and friendly-fire toggles.
* **[runtime/ui/menu.mm](runtime/ui/menu.mm)**: Adds `coop_trial_draw(ImGuiIO&, float)` for banners and the top-right LAN Scoreboard HUD.

### Overlay, Launcher, Tests & CI
* **[Co-op/nup_reader.py](Co-op/nup_reader.py)**: Read-only NUP v1 container reader (`zstandard`) with on-demand extraction cache (`<overlay>/.nup_cache`).
* **[Co-op/build_overlay.py](Co-op/build_overlay.py)**: Uses `nup_reader` transparently via `vanilla_file()` / `game_file()` / `aoc_game_file()`; parses `Map/AocField/Static.smubin` to generate `<overlay>/coop_trial_floors.txt`; writes the Trial rooms' `<actor>_<HashId>` names from their `_Static`/`_Dynamic` units to `<overlay>/coop_trial_flags.txt`; `OVERLAY_VERSION = '2026-12-30-trial-rerun'`.
* **[Co-op/setup_coop.sh](Co-op/setup_coop.sh) / [Co-op/play_coop.sh](Co-op/play_coop.sh) / [Co-op/launcher/coop_launcher.c](Co-op/launcher/coop_launcher.c)**: Detect `extracted/nup.txt` alongside `extracted/romfs/Pack/TitleBG.pack`. `setup_coop.sh` prefers Python 3.12/3.13/3.11 (for prebuilt `oead==1.3.0` wheels).
* **[tests/test_coop_trial.c](tests/test_coop_trial.c)**: Unit tests for `CoopTrialEv` and `CoopScoreEv` schema validation and bounds checking.
* **[tests/test_coop_farhost.inc](tests/test_coop_farhost.inc)** (`test_coop_net multi-farhost`): also checks that every enemy beyond the first packet is sent, for 10, 24 and 64 enemies.
* **[.github/workflows/build-trial-release.yml](.github/workflows/build-trial-release.yml)**: CI workflow producing both Windows (`SavageWind-Coop.zip`) and Linux (AppImage and `SavageWind-Coop-linux-x86_64.tar.gz`) release bundles.

---

## 4. Build, Test & Run Commands

### Linux Build (Fast Incremental, Reuses Installed `swgame.so`)
```bash
cd SavageWindTOSCoop
make -j$(nproc) DEPINC="-I$PWD/build/vk-headers/include" build/savagewind
```
*(If system `vulkan-headers` is installed in `/usr/include/vulkan`, omit `DEPINC=...`.)*

### Unit Tests (ASan + UBSan)
```bash
clang -O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined \
  -Wall -Wno-unused-function -Iruntime -D_GNU_SOURCE tests/test_coop_trial.c -o build/test_coop_trial -lpthread -lm -ldl && ./build/test_coop_trial
clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_downed.c -o build/test_coop_downed && ./build/test_coop_downed
clang -O1 -Wall -Wno-unused-function -Iruntime tests/test_coop_downed_die.c -o build/test_coop_downed_die && ./build/test_coop_downed_die
python3 tools/test_setting_names.py clang
```

### Overlay Setup & Launch (Linux)
```bash
bash Co-op/setup_coop.sh --game ~/.local/share/savagewind/extracted
bash Co-op/play_coop.sh --split   # 2-4p local split-screen test
bash Co-op/play_coop.sh --menu    # LAN/online Host or Join via Co-op menu
```

### CI Builds & Releases (AppImage + Windows)
GitHub Actions workflow [`.github/workflows/build-trial-release.yml`](.github/workflows/build-trial-release.yml) builds and uploads all packages on every push to `main`, and automatically publishes them as GitHub Release assets on any `v*` tag push (or via manual `workflow_dispatch` with a `release_tag` input):
* **`SavageWind-TOS-Coop-windows-standalone.zip`** (+ `.sha256`, Windows `GAMELIB_ID = 9c2e5aa9f08d79f1`, compat `647bb69a3a6f67b4`) — complete all-in-one standalone Windows Savage Wind `0.7.3-beta.1` folder (`savagewind.exe`, LGPL FFmpeg 9.0.2 + SDL3/shaderc DLLs, `swgen/`, `zig/`, `gamelib-src/`) with `Co-op/` pre-installed inside it.
* **`SavageWind-Coop.zip`** (+ `.sha256`) — lightweight drop-in `Co-op/` add-on folder for existing stock Savage Wind `0.7.3-beta.1` Windows installs (reuses the same `RELEASE=1` LGPL-FFmpeg `savagewind.exe`; its auto-updater points at `zaylman/SavageWindTOSCoop/releases/latest`).
* **`Savage_Wind-0.7.3-beta.1-x86_64.AppImage`** (Linux `GAMELIB_ID = ca2247b5452fb5a4`, compat `5f94516cd2ee9308`) — standalone Linux AppImage with Trial of the Sword Co-op built in.
* **`SavageWind-Coop-linux-x86_64.tar.gz`** (+ `.sha256`) — ready-made Linux `Co-op/` bundle with frozen `overlay-builder` (`oead` + `zstandard`), `setup_coop.sh`, and `play_coop.sh`.

Or on a local Windows PC, run:
```powershell
powershell -ExecutionPolicy Bypass -File Co-op\build_coop.ps1 -Setup
```

---

## 5. Known Verification Gaps & Future Polish Ideas
* **Checked live (2026-12-30, Linux, two instances on one PC over loopback):** quick-launch of all three courses from an early save; portal advance and synced warps with a teammate alive, downed or spectating; revive by holding `A`; team wipe and restart; portal lock with extra enemies alive (no re-trigger loop for the host or the guest); late join and rejoin; 24 (`x3`) and 32 (`x4`) enemies equal on both sides; 5% loss with 40-80 ms delay.
* **Not checked yet:**
  1. More than two players in one session, separate PCs, Windows, split screen, real controllers, voice and sound.
  2. Later floors, lava/water/void deaths in the rooms that have them, and the Goal room (`B-5 Goal`) completion.
  3. Clearing an `x3`/`x4` room by hand up to the exit (test commands were used to kill enemies).
* **Known problems:**
  * The pouch strip has no restore: items are gone if the game saves afterwards. Players are told to back up their save.
  * Once, with the host spectating on floor 3, the room was never reported as cleared. A repeat on floor 1 worked; the cause is unknown.
* **Optional nice-to-haves if time allows:**
  * Host option for **Ready-up / All-at-portal** vs. **First-to-portal** floor advancement (if players want extra time to loot/cook before warping).
  * Rest-floor (`Supply_*`) auto-heal or extra fairy/cooking-pot bonus for 6 players.
  * Per-floor timer / split timer on the Trial HUD for speedrun bragging rights.
