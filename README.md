[README.md](https://github.com/user-attachments/files/36610133/README.md)
# Dying Light Script Hook Randomiser 1.1

A randomiser for **Dying Light 1** (PC, Steam, game version 1.55) that rolls while you play. A small DLL loads with the game and picks encounters, crowds, loot, shop stock, weapon stats, XP and dialogue fresh each time, instead of once at install. You set it up in a mod menu.

It is separate from the script-only Dying Light Randomiser Mod 2.x, and you don't need that mod: its builder is included.

**Players:** download the zip from Releases, unzip it, run `Script Hook Menu.bat`, tick "Install the Script Hook" and your options, press **Apply**. The full guide is in [`README.txt`](README.txt). Back up your save first.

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

- With the DLC map fix on, going back to the main menu from the Slums, Old Town or another Harran map can crash the game. Quit to the desktop instead.
- The game can crash while it is closing.
- Only tested in single player. The options don't turn themselves off online. "Export" (for co-op) has not been tested with two players.
- Antivirus programs may warn about the DLL because it is unsigned.

## Credits

DK05 for DK_ModSettings (`src\dk_modsettings.h` is its public header), and the author of the "instant loading" mod, whose one-byte change the Instant loading option repeats. Unofficial fan mod, not connected to Techland.
