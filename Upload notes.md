# Upload notes (for you, not part of the download)

## Nexus

1. Make a new mod page (or a new file on your existing page) and upload `Dying-Light-Script-Hook-Randomiser-1.0.zip` as the main file, version **1.0**.
2. Paste the description below. Put your GitHub link where it says YOUR GITHUB LINK.
3. If Nexus asks about the DLL, send them the GitHub link. The README there lists everything the mod reads and writes.
4. Check Nexus' rules on labelling AI-assisted mods: this one was written with Claude.

Screenshots worth adding: the menu's Enemies tab, a varied crowd, the rainbow UI, a random shop, a weapon with wild stats.

### Short summary

Randomises enemies, loot, shops, weapons, XP and dialogue while you play. Set up in a simple menu. No other mod needed.

### Description (BBCode)

```
[size=5][b]Script Hook Randomiser[/b][/size]
A randomiser that rolls [b]while you play[/b]. Encounters, crowds, loot, shops, weapon stats, XP and dialogue are picked fresh each time, instead of once when you install.

[b]You don't need the original Randomiser Mod.[/b] If you have it, it keeps working.

[size=4][b]What it can randomise[/b][/size]
[list]
[*][b]Enemies:[/b] noise and viral spawns from a big pool you choose yourself, encounter enemies, street crowds, and the zombies lying in unclaimed safe zones
[*][b]Loot:[/b] containers, bodies, items lying around, shops, Quartermaster and quest rewards
[*][b]Weapons:[/b] tier, level, damage, durability, price and elemental mods
[*][b]XP:[/b] every gain is multiplied, from mild to wild
[*][b]Dialogue:[/b] every spoken line can be swapped for another recorded line
[*][b]Interface:[/b] random, custom or rainbow colours
[/list]
Extras: instant loading, extra field of view, quick exit, a fix for crashes on the DLC side maps, and in-game settings if you have DK_ModSettings.

[size=4][b]Requirements[/b][/size]
Dying Light 1 on Steam, version 1.55, Windows 10 or 11. The Following and Hellraid are optional.

[size=4][b]Install[/b][/size]
[list=1]
[*][b]Back up your save.[/b] Random items and XP stay in it.
[*]Unzip the whole folder anywhere and close the game.
[*]Run [b]Script Hook Menu.bat[/b].
[*]Tick "Install the Script Hook" and the options you want, then press [b]Apply[/b].
[/list]
To remove it, press [b]Uninstall...[/b] in the same menu.

[size=4][b]Known problems[/b][/size]
[list]
[*]With the DLC map fix on, going back to the main menu from the Slums / Harran crashes the game. Quit to the desktop instead.
[*]The game can crash while it is closing.
[*]Only tested in single player. "Export" for playing with a friend is experimental and untested with two players.
[*]It won't install over another mod's winmm.dll.
[*]An antivirus may warn about the DLL because it isn't signed. The full source code: YOUR GITHUB LINK
[/list]

[size=4][b]Credits[/b][/size]
DK05 for DK_ModSettings, and the author of the "instant loading" mod, whose one-byte change that option repeats.
```

## GitHub

1. Make a new repository, for example `dying-light-script-hook-randomiser`.
2. Upload everything **inside** `GitHub - dying-light-script-hook-randomiser`.
3. Releases > Draft a new release, tag `v1.0`, attach the same zip, and paste this:

```
## Dying Light Script Hook Randomiser 1.0

**Download:** `Dying-Light-Script-Hook-Randomiser-1.0.zip` below. Back up your save, unzip anywhere, run `Script Hook Menu.bat`, tick your options, press Apply.

First public release. Randomises enemies, loot, shops, weapons, XP, dialogue and interface colours while you play. The original Randomiser Mod is not needed.

For Dying Light 1 on Steam, version 1.55. Known problems are in `README.txt`.

SHA-256 of `bin\winmm.dll`: CCE9D5BD91AC7230B1145CD45B0A7096A61C3153277CD5B0D0A6FDD350C69BBD
```