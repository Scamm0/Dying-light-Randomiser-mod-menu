Dying Light - Script Hook Randomiser   (version 1.0)
====================================================

A randomiser for Dying Light 1 that rolls while you play: enemies, loot, shops, weapons, XP, dialogue and more are
picked fresh each time, instead of once when you install. Everything is chosen in a small mod menu.

REQUIREMENTS
    - Dying Light 1 on PC (Steam), game version 1.55. On any other version the Script Hook only writes its log and
      changes nothing.
    - Windows 10 or 11 (the menu uses the built-in PowerShell - nothing else to install).
    - The Following and Hellraid DLCs are optional. Without them, their enemies are left out.
    - You do NOT need the original Dying Light Randomiser Mod. This one makes the files it needs by itself.
      If you do have 2.x installed, it keeps working and this menu shows its settings.

BACK UP YOUR SAVE FIRST
    Random loot, weapons, rewards and XP you pick up stay in your save, also after you remove the mod.

INSTALL
    1. Unzip the whole folder anywhere (e.g. your Documents). Keep the files together.
    2. Close Dying Light.
    3. Double-click "Script Hook Menu.bat".
    4. Check the Dying Light folder at the top. The menu finds it in your Steam libraries by itself; if not, press
       Browse and pick the folder with DyingLightGame.exe in it.
    5. Tick "Install the Script Hook", tick the options you want, and press Apply. Then start the game.

    Hover over any option to read more about it. The ticks always show what is in your game folder now.
    To change something later: close the game, open the menu, change the ticks, press Apply.

OPTIONS
  Enemies
    Spawns                   Biters and virals from spawn points become random specials, humans and more. You choose
                             which enemies can appear in "Enemy spawn pool selection". These are rolled when you
                             press Apply; everything marked Script Hook is rolled in game.
    Random enemy AI          Experimental. Enemies keep their body but act like another enemy.
    Random encounters        Every enemy in an encounter is rolled fresh, every time.
    Varied crowds            Street crowds become a mix of zombies: police, soldiers, burning, poison, night walkers,
                             bucketheads and more. "+ special infected" adds Goons, Toads, Demolishers, virals...
    Random lying zombies     The zombies lying in unclaimed safe zones, Goon areas and airdrop spots. A few unique
                             ones (hazmat suits, some Goons) stay as they are.

  Loot and items
    Loot can be anything, any item at all, items lying around the world, shop and Quartermaster stock, quest rewards,
    weapon tiers, stats and elemental mods, and random rolls that no longer repeat after each launch.
    Quest items, keys and collectables are left alone.

  XP
    Every XP gain is multiplied by a random number: Mild (half to double), Medium (a quarter to 4 times) or
    Wild (a tenth to 10 times).

  UI and dialogue
    Random, custom or rainbow interface colours, with or without icons. Dialogue from anywhere: every spoken line is
    swapped for another recorded line as it plays, from anyone or only from the same speaker.

  Fixes
    DLC map fix              Stops crashes on the DLC side maps (Prison, Be the Zombie tutorial...) when DLC enemies
                             are on. See Known problems.
    Quick exit               The game closes as soon as you quit to the desktop.

  Bonus
    Instant loading, extra field of view, and a Script Hook Randomiser tab in the game's pause menu if you also have
    the DK_ModSettings mod by DK05.

PLAYING WITH A FRIEND (EXPERIMENTAL)
    Not tested with two players yet, and the game may switch multiplayer off when game files are modified.
    Both players need the same DW\Data3.pak. "Export (experimental)" makes a zip with yours and steps for your friend.
    The zip does not include the Script Hook, whose options have only been tested in single player and do not turn
    themselves off online.

KNOWN PROBLEMS
    - With the DLC map fix on, the game crashes when you go back to the main menu from the Slums / Harran.
      Quit to the desktop from there instead.
    - The game can crash while it is closing, which leaves a crash report behind.
    - DLC voices in Harran use about 400 MB more memory, and Bozak Horde and Hellraid lines have no lip-sync.
    - Don't install it together with another mod that uses its own winmm.dll. The menu won't overwrite that file.
    - The Script Hook is a DLL without a paid signature, so an antivirus may warn about it. The full source code is on
      the mod's GitHub page if you want to check it or build it yourself.

WHAT IT CHANGES
    In the Dying Light folder:
        winmm.dll                    the Script Hook itself
        RandomiserHook\              its settings and the small files it makes from your own game files
        DW\Data3.pak                 only with options under Spawns or random UI colours: the empty slot the game
                                     has for mods. A Data3.pak from another mod is left alone.
        DW_DLC17\DataDLC17_2.pak     only with "Hellraid enemies in The Following too". The original is kept next
                                     to it as *.randomiser-backup and put back when you turn the option off.
        randomiser_hook.log, randomiser_items.txt and, after a crash, randomiser_crash_<date>.log
    Your menu choices are saved in hook-menu-settings.json next to the menu.
    It does not use the internet and does not edit your save files.

UNINSTALL
    Open the menu and press "Uninstall...". It removes the Script Hook, its folder and the Data3.pak it made, and puts
    the game's original file back. It asks whether to keep the logs. If you installed the original Randomiser Mod
    yourself, remove that from its own menu.

SOMETHING WENT WRONG?
    Send randomiser_hook.log and the newest randomiser_crash_<date>.log, both in the Dying Light folder
    ("Open game folder" in the menu), and say what you were doing.

CREDITS
    - DK05 for DK_ModSettings and its public header.
    - The author of the "instant loading" mod, whose one-byte change the Instant loading option repeats.
    - Techland for Dying Light. This is an unofficial fan mod. No game files are included.
