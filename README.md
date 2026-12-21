[README.md](https://github.com/user-attachments/files/36671744/README.md)
# Dying Light Script Hook Randomiser 1.2 beta

A randomiser for **Dying Light 1** (PC, Steam, game version 1.55) that rolls while you play. A small DLL loads with the game and picks encounters, crowds, loot, shop stock, weapon stats, XP and dialogue fresh each time, instead of once at install. You set it up in a mod menu.

It is separate from the script-only Dying Light Randomiser Mod 2.x, and you don't need that mod: its builder is included.

## What it can randomise

- **Enemies:** noise and viral spawns from a pool you choose, encounters, street crowds, zombies lying in unclaimed safe zones, and zombies eating bodies (experimental)
- **Looks (experimental):** random outfits and faces, or any model at all, even for quest givers and cutscene actors
- **NPC weapons (experimental):** enemies and NPCs carry random weapons, from their own kind or any melee weapon in the game
- **Loot:** containers, bodies, items lying around, shops, Quartermaster and quest rewards
- **Weapons:** tier, level, damage, durability, price and elemental mods
- **XP:** every gain is multiplied by a random number, from mild to wild
- **Dialogue:** spoken lines are swapped for other recorded lines
- **Interface:** random, custom or rainbow colours

Extras: instant loading, extra field of view, quick exit, a fix for crashes on the DLC side maps, and in-game settings if you have DK_ModSettings.

## Install

Needs Dying Light 1 on Steam (version 1.55) and Windows 10 or 11. The Following and Hellraid are optional.

1. **Back up your save.** Random items and XP stay in it.
2. Download the zip from Releases and unzip the whole folder anywhere.
3. Close the game and run `Script Hook Menu.bat`.
4. Tick "Install the Script Hook" and the options you want, then press **Apply**.

**Update:** unzip the new version to a new folder, open its menu and press **Apply**. Your options stay ticked.

**Uninstall:** press **Uninstall...** in the same menu.

Every option is explained in [`README.txt`](README.txt), and changes are in [`CHANGELOG.txt`](CHANGELOG.txt).

## What's in here

| Path | What it is |
|---|---|
| `Script Hook Menu.bat` / `.ps1` | The mod menu (Windows PowerShell 5.1, Windows Forms). |
| `bin\winmm.dll` | The compiled Script Hook, built from `src` with `build.cmd`. |
| `src\` | The complete C++ and assembly source of the DLL. |
| `r2\` | Unchanged copies of two scripts from the Randomiser Mod 2.1: the builder that makes `DW\Data3.pak`, and its menu file, which is only read for the enemy list. |
| `tools\make_*.ps1` | Scripts the menu runs on Apply. They read your own game files and write small lists and paks to `RandomiserHook`. |
| `tools\check_exports.ps1`, `tools\gen_exports.ps1`, `test\`, `build.cmd` | Only for building the DLL. Not in the player download. |

## How it works

- The game loads `winmm.dll` by name. This one sits in the game folder, passes every call on to the real Windows `winmm.dll`, and starts the Script Hook.
- It checks the game's version first. On anything but 1.55.0 it writes its log and changes nothing.
- It changes the game only in memory, while it runs. No game program file is edited.
- Files in `RandomiserHook` are added on top of the game's own with the engine's `fs::add_source`.
- Each option is a small text file in `RandomiserHook`. No file means the option is off.

## What it does and doesn't do

**Network:** none. There are no web requests, downloads or uploads.

**Reads:** Steam's install path from the registry, `libraryfolders.vdf`, `appmanifest_239140.acf` (game language), and the game's and DLCs' `.pak` files.

**Writes in the game folder:**
- `winmm.dll` and the `RandomiserHook` folder
- `DW\Data3.pak`, only for spawn options and random interface colours. Another mod's `Data3.pak` is left alone.
- `DW_DLC17\DataDLC17_2.pak`, only with "Hellraid enemies in The Following too". The original is kept as `*.randomiser-backup` and restored when the option is turned off.
- `DW_DLC17\DataDLC17_1.pak` is reset to the game's original placeholder if something changed it.
- `randomiser_hook.log`, `randomiser_items.txt`, and `randomiser_crash_<date>.log` after a crash. These stay on your PC.

**Writes in its own folder:** `hook-menu-settings.json` (your choices).

**Saves:** save files are not edited. Items and XP you get in game are saved by the game as usual.

**Why `-ExecutionPolicy Bypass`:** Windows blocks unsigned PowerShell scripts by default. The flag applies only to the menu's own PowerShell process and changes no system setting.

No game files are included. Everything is made from the player's own installation.

## Building

Needs Visual Studio Build Tools 2022 (C++ x64). Run `build.cmd`. It builds `bin\winmm.dll`, compares its export table with the Windows `winmm.dll`, and runs a small test program.

## Known problems

- This is a beta. Random looks and random NPC weapons are new and lightly tested, above all in The Following and through whole quest lines. A cutscene or quest could look wrong or get stuck, so keep a save backup.
- With the DLC map fix on, going back to the main menu from the Slums, Old Town or another Harran map can crash the game. Quit to the desktop instead.
- The game can crash while it is closing.
- Only tested in single player. The options don't turn themselves off online. "Export" (for co-op) has not been tested with two players.
- Antivirus programs may warn about the DLL because it is unsigned.

## Credits

DK05 for DK_ModSettings (`src\dk_modsettings.h` is its public header), and the author of the "instant loading" mod, whose one-byte change the Instant loading option repeats. ThorNordBjorn suggested random looks and fellowbeing suggested random NPC weapons. Unofficial fan mod, not connected to Techland.
