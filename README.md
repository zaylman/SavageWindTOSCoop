<div align="center">

# Savage Wind: Trial of the Sword Co-op

**2–8 player LAN & online multiplayer *Trial of the Sword*** — a full custom build of
[Savage Wind](https://github.com/Revivedx/SavageWindRecomp) (based on
[SavageWind-Coop](https://github.com/Jaumjvrs/SavageWind-Coop)) with dedicated co-op Trial of the Sword rules,
synced floor progression, 6-player scaling, revives/spectating, friendly fire, and a live LAN scoreboard.

[![Download Latest Release](https://img.shields.io/badge/download-latest%20release-2EA44F?style=for-the-badge)](https://github.com/zaylman/SavageWindTOSCoop/releases/latest)
&nbsp;
![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0078D6?style=for-the-badge)
&nbsp;
![Players](https://img.shields.io/badge/players-2%E2%80%938%20(built%20for%206)-5DA130?style=for-the-badge)

</div>

> [!IMPORTANT]
> **No Nintendo game files are included.** Every player provides their own legally obtained backup of
> *The Legend of Zelda: Breath of the Wild* (v1.9.0 + DLC 3.0 `.nup` or extracted RomFS). Everything else — the
> Savage Wind runtime, first-time game-code builder (`swgen` + `zig`), and co-op overlay builder — is included in the
> standalone releases below.

---

## Trial of the Sword Co-op Features

- **Quick-Launch Any Trial (No Late-Game Save Needed):** From **Co-op → Trial** (`F8`), the host starts **Beginning**, **Middle**, or **Final Trials** straight from any save. Every player's pouch is automatically stripped for the run and the entire squad warps directly to Floor 1.
- **Synced Floor Warps:** When a room is cleared and anyone enters the exit portal, all players advance together onto the next floor.
- **6-Player Difficulty Scaling:** Enemy HP scaling per player + **Extra Enemies (`x2`–`x4`)** work inside Trial rooms (including Wizzrobes, Octoroks, and Guardian Scouts). Every guest gets up to 64 enemies per room. Exit portals stay locked with a HUD banner until the extra enemies in the room are defeated.
- **Downed Revives, Spectate & Team Wipe:**
  - Going down on land starts a **30 s revive window** (teammates hold **A** nearby to revive).
  - Bleed-out, lava, or void falls enter **Spectate** mode instead of ejecting you back to Korok Forest — you automatically respawn alive when the squad advances to the next floor.
  - Only a **full squad wipe** (0 players alive) resets everyone back to Floor 1.
- **Per-Player Loot:** Each player gets their own weapons, arrows, food, and chests on every floor (no fighting over one wooden stick).
- **Live LAN Scoreboard & HUD:** Shows current course, floor number, remaining extra enemies, and live per-player **Kills, Revives, Downs, Damage, and Status**.
- **6-Player Friendly Fire:** Friendly fire toggle works across all remote players, plus an optional **Lethal Friendly Fire** toggle for maximum LAN chaos.
- **All Upstream Co-op Features Included:** Open-world co-op, shrines, Divine Beasts, proximity voice chat, split screen (up to 4 players per PC), and Steam/UPnP/LAN networking.

---

## Downloads & Setup

Grab the files for your OS from the **[Releases page](https://github.com/zaylman/SavageWindTOSCoop/releases/latest)**:

### Windows (All-in-One — Recommended for New PCs)
Download **`SavageWind-TOS-Coop-windows-standalone.zip`** (includes the full **Savage Wind `0.7.3-beta.1`** runtime, DLLs, `swgen` + `zig` setup tools, **and** the `Co-op` folder pre-installed):
1. Extract the zip anywhere (e.g. `C:\Games\Savage Wind\`).
2. **First time only:** Run `savagewind.exe` once and select your BotW 1.9.0 + DLC `.nup` file so it builds `swgame.dll` on your PC.
3. Launch **`Co-op\Savage Wind Co-op.exe`** — on first launch it automatically builds the co-op character & Trial floor overlay from your `.nup` (no Python install needed).

> **Already have Savage Wind `0.7.3-beta.1` installed on Windows?** You can download just the smaller **`SavageWind-Coop.zip`**, unzip its `Co-op\` folder next to your existing `savagewind.exe`, and launch `Co-op\Savage Wind Co-op.exe`.

### Linux (Steam Deck / Desktop Linux x86-64)
1. **If you don't have Savage Wind `0.7.3-beta.1` set up yet:** Download **`Savage_Wind-0.7.3-beta.1-x86_64.AppImage`**, `chmod +x` it, and run it once with your BotW 1.9.0 + DLC `.nup` so it builds `~/.local/share/savagewind/extracted/swgame.so`.
2. Download **`SavageWind-Coop-linux-x86_64.tar.gz`** and extract the `Co-op/` folder:
   ```bash
   tar -xzf SavageWind-Coop-linux-x86_64.tar.gz
   bash Co-op/setup_coop.sh          # one-time overlay + Trial floor table build (reads .nup directly)
   bash Co-op/play_coop.sh --menu    # launch with Co-op menu
   ```
   *(No compiler or Python install needed — the Linux bundle ships a self-contained overlay builder.)*

---

> [!WARNING]
> **Back up your save before you start a Trial.** Starting one empties every player's pouch, and nothing gives the items
> back afterwards. It also unlocks the paraglider, because the game throws players without it out of the Trial.

## Hosting a LAN Party Session

1. **Host:** Launch co-op, load any save, press **`F8`** → **Host** (note your LAN IP, e.g. `192.168.x.x`, and room code — or use Steam friends / UPnP).
2. **Friends (up to 7 joiners):** Press **`F8`** → **Join**, enter the host's LAN IP and room code.
3. **Start the Trial:** Once everyone is in, the host opens **`F8` → Co-op → Trial**, adjusts **Extra Enemies**, **Enemy Life**, **Friendly Fire / Lethal FF**, and clicks **Start Beginning / Middle / Final Trials**.
4. **Joining late or after a crash:** join as usual, then the host clicks **Sync squad to my floor**. You arrive with the same hearts, stamina and empty pouch as everyone else.

Every player needs the **same release**. After an update, the co-op files are rebuilt once at the next start.

**Upload speed (online play):** a room with more than 16 enemies (**Extra Enemies**) uses up to about 60 KB/s more of the host's upload for each guest.

---

## What Has Been Tested

| Tested in the game (Linux, two games on one PC) | Not tested yet |
|---|---|
| First floors of the Beginning, Middle and Final Trials | Later floors, the Goal room and finishing a Trial |
| Shared kills, floor changes, revives, team wipe and restart | More than two players in one session |
| Joining late and rejoining after a crash | Separate PCs, Windows, split screen, real controllers |
| Extra Enemies `x3` and `x4` (24 and 32 enemies on both screens) | Clearing a whole `x3`/`x4` room by hand |
| 5% packet loss with 40-80 ms delay, an 8 s dropout | Voice chat and sound |

---

## Project Documentation & Credits

- Architecture & protocol specification: [spec.md](spec.md)
- Technical design decisions: [decisions.md](decisions.md)
- Upstream projects:
  - [Revivedx/SavageWindRecomp](https://github.com/Revivedx/SavageWindRecomp) — Breath of the Wild native PC static recompilation
  - [Jaumjvrs/SavageWind-Coop](https://github.com/Jaumjvrs/SavageWind-Coop) — Co-op networking, avatar, enemy, and sync foundation
