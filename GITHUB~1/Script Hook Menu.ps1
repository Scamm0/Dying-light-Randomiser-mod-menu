# Mod menu for the Dying Light Script Hook Randomiser. Start it with "Script Hook Menu.bat".
# The ticks show what is in the game folder now; press Apply to make the game folder match them.
# Close the game first.
#
# What Apply touches:
#   - winmm.dll and the RandomiserHook folder in the game folder (the Script Hook's own options);
#   - DW\Data3.pak, only when an option on the Enemies tab's 2.0 section or the 2.0 random UI colours changed:
#     the 2.0 randomiser's build.ps1 is run again with exactly the settings the installed Data3.pak was built with
#     (read from its randomiser_settings.txt, seed included), with only those options changed. So loot, shops and
#     everything else 2.0 rolled stay the same. Nothing in the 2.0 folder is changed.
#     If 2.0 isn't installed, Apply makes its files itself with the copy of build.ps1 in the r2 folder.
# The enemy list and its groups are read from the 2.0 menu (Randomiser Menu.ps1), so both menus always agree.
# The map fixes are built from what 2.0 installed, so Apply here also after every install from the 2.0 menu.
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
[Windows.Forms.Application]::EnableVisualStyles()

$here     = $PSScriptRoot
$dll      = Join-Path $here 'bin\winmm.dll'
$tools    = Join-Path $here 'tools'
$settings = Join-Path $here 'hook-menu-settings.json'
$bundledR2 = Join-Path $here 'r2'   # build.ps1 and Randomiser Menu.ps1 of 2.1, for players without the 2.0 randomiser
$product  = 'Dying Light Script Hook Randomiser'
$warnColour = [Drawing.Color]::FromArgb(190, 60, 0)
$noteColour = [Drawing.Color]::FromArgb(90, 90, 90)

# Finds Dying Light in any Steam library (Steam's registry path + libraryfolders.vdf); "" if not found.
function Find-DyingLight {
    $steam = @()
    foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
        try { $p = Get-ItemProperty $k -ErrorAction Stop; $steam += @($p.SteamPath, $p.InstallPath) | Where-Object { $_ } } catch {}
    }
    $libs = @()
    foreach ($s in $steam | Select-Object -Unique) {
        $s = $s -replace '/', '\'; $libs += $s
        $vdf = Join-Path $s 'steamapps\libraryfolders.vdf'
        if (Test-Path $vdf) { $libs += [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"') | ForEach-Object { $_.Groups[1].Value -replace '\\\\', '\' } }
    }
    foreach ($l in $libs | Select-Object -Unique) {
        $g = Join-Path $l 'steamapps\common\Dying Light'
        if (Test-Path (Join-Path $g 'DyingLightGame.exe')) { return $g }
    }
    ''
}
function Test-Game([string]$g) { $g -and (Test-Path (Join-Path $g 'DyingLightGame.exe')) }
function Test-R2([string]$d) { $d -and (Test-Path (Join-Path $d 'build.ps1')) -and (Test-Path (Join-Path $d 'Randomiser Menu.ps1')) }

# Saved menu settings: game folder, 2.0 folder, custom UI colours.
$saved = $null
if (Test-Path $settings) { try { $saved = Get-Content $settings -Raw | ConvertFrom-Json } catch {} }
$game = if ($saved -and $saved.Game) { "$($saved.Game)" } else { '' }
if (-not (Test-Game $game)) { $game = Find-DyingLight }
$UiGroups = [ordered]@{
    orange = @('Orange highlights', 'The main accent: selections, highlights and most of the HUD''s orange.', '#dd8b1b')
    red    = @('Reds', 'Warnings, danger, damage and low health.', '#d62c42')
    lime   = @('Yellow-greens', 'Yellow-green parts of the HUD and menus.', '#77b60d')
    green  = @('Greens', 'Green parts of the HUD and menus.', '#00c814')
    blue   = @('Blues and purples', 'The few blue and purple parts.', '#3c78d8')
    text   = @('White and grey text', 'Text only (not backgrounds). Stays bright enough to read on the black backgrounds.', '#ffffff')
    icons  = @('Icons', 'HUD, radar, map and item icons that are white or grey (icons that already have a colour follow the groups above).', '#ffd000')
}
$script:uiCustom = [ordered]@{}
if ($saved -and $saved.UiCustom) { foreach ($p in $saved.UiCustom.PSObject.Properties) { if ($UiGroups.Contains($p.Name) -and "$($p.Value)" -match '^#[0-9a-fA-F]{6}$') { $script:uiCustom[$p.Name] = "$($p.Value)" } } }

# 2.0 randomiser link ---------------------------------------------------------------------------------
# Enemy groups (and the 2.0 defaults) come from the 2.0 menu file itself, without running it.
$script:EnemyGroups = $null; $script:r2Switches = @(); $script:r2Error = ''
function Import-R2([string]$dir) {
    $script:EnemyGroups = $null; $script:r2Switches = @(); $script:r2Error = ''
    if (-not (Test-R2 $dir)) { $script:r2Error = 'The 2.0 randomiser folder (with build.ps1 and Randomiser Menu.ps1) was not found.'; return }
    try {
        $ast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $dir 'Randomiser Menu.ps1'), [ref]$null, [ref]$null)
        foreach ($st in $ast.EndBlock.Statements) {
            if ($st -is [Management.Automation.Language.AssignmentStatementAst] -and $st.Left.VariablePath.UserPath -eq 'EnemyGroups') {
                $script:EnemyGroups = & ([scriptblock]::Create($st.Right.Extent.Text))
            }
        }
        $bast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $dir 'build.ps1'), [ref]$null, [ref]$null)
        $script:r2Switches = @($bast.ParamBlock.Parameters | Where-Object { $_.StaticType -eq [switch] } | ForEach-Object { $_.Name.VariablePath.UserPath })
        if (-not $script:EnemyGroups) { $script:r2Error = 'Could not read the enemy list from the 2.0 menu.' }
    } catch { $script:r2Error = "Could not read the 2.0 randomiser: $($_.Exception.Message)" }
}
# The settings the installed DW\Data3.pak was built with: an ordered list of @(name, value-or-$null), or $null.
function Read-Installed2([string]$g) {
    $pak = Join-Path $g 'DW\Data3.pak'
    if (-not (Test-Path $pak)) { return $null }
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $z = [IO.Compression.ZipFile]::OpenRead($pak)
        try {
            $e = $z.GetEntry('randomiser_settings.txt'); if (-not $e) { return $null }
            $rd = New-Object IO.StreamReader($e.Open()); $t = $rd.ReadToEnd(); $rd.Dispose()
        } finally { $z.Dispose() }
        $line = ($t -split "`r?`n" | Where-Object { $_ -like 'build.ps1*' } | Select-Object -First 1)
        if (-not $line) { return $null }
        $tok = @(($line.Substring(9).Trim()) -split '\s+' | Where-Object { $_ })
        $pairs = New-Object Collections.ArrayList
        for ($i = 0; $i -lt $tok.Count; $i++) {
            if ($tok[$i] -notlike '-*') { continue }
            $n = $tok[$i].Substring(1)
            if ($script:r2Switches -contains $n) { [void]$pairs.Add(@($n, $null)) }
            elseif ($i + 1 -lt $tok.Count) { [void]$pairs.Add(@($n, $tok[$i + 1])); $i++ }
        }
        , $pairs
    } catch { $null }
}
# The 2.0 builder and enemy list to use: the copy that comes with the Script Hook.
function Get-R2Dir { $bundledR2 }
# True when DW\Data3.pak is missing or Steam's empty placeholder (so no mod uses it).
function Test-VanillaData3([string]$g) {
    $pak = Join-Path $g 'DW\Data3.pak'
    if (-not (Test-Path $pak)) { return $true }
    if ((Get-Item $pak).Length -gt 1000) { return $false }
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $z = [IO.Compression.ZipFile]::OpenRead($pak)
        try { -not @($z.Entries | Where-Object { $_.FullName -ne 'placeholder.file' }).Count } finally { $z.Dispose() }
    } catch { $false }
}
# RandomiserHook\r2_made_here.txt holds the hash of a Data3.pak this menu made for a player without 2.0. A Data3.pak the 2.0
# menu installs later has another hash, so it's never taken for ours.
function Set-OurR2([string]$g) { Set-Content (RH $g 'r2_made_here.txt') (Get-FileHash (Join-Path $g 'DW\Data3.pak')).Hash -Encoding ascii }
function Test-OurR2([string]$g) {
    $mk = RH $g 'r2_made_here.txt'; $pak = Join-Path $g 'DW\Data3.pak'
    (Test-Path $mk) -and (Test-Path $pak) -and "$(Get-Content $mk -TotalCount 1)".Trim() -eq (Get-FileHash $pak).Hash
}
# What a first install uses: the 2.0 menu's own defaults. The rest (loot, shops, crowds...) is off: the Script Hook rolls those in game.
$FirstEnemies = @(@('FreaksInHarran', $null), @('Freaks', 'Ultra'))
$FirstFixed   = @('-CrowdMode', 'Off', '-Loot', 'Off', '-Shops', 'Off', '-Quartermaster', 'Off', '-Tiers', 'Off', '-Quantity', 'Off', '-WorldColours', 'Off', '-QuestRewards', 'Off', '-Dialogue', 'Off')

# Options this menu manages; every other 2.0 setting is passed on as installed.
$Managed = 'NoSpawns', 'DayOnly', 'NoVirals', 'FreaksInHarran', 'MotherInHarran', 'FollowingArchive', 'Events', 'Friendlies', 'IcedBolter',
           'Volatiles', 'Hellraid', 'HellraidFollowing', 'Mother', 'Freaks', 'Exclude', 'NoFollowing', 'AISwap', 'UIColours', 'UIIcons', 'Seed'
# 2.0 spawn groups that are switched on by a build option (the rest are always available)
function Get-GroupSwitch([string]$group) {
    switch -Wildcard ($group) { 'Event enemies' { 'Events' } 'Friendly NPCs' { 'Friendlies' } 'Iced Bolter' { 'IcedBolter' } 'Volatiles' { 'Volatiles' } 'Hellraid' { 'Hellraid' } 'The Mother*' { 'Mother' } default { '' } }
}
function Get-Arg($pairs, [string]$n) { foreach ($p in $pairs) { if ($p[0] -eq $n) { return , $p } }; $null }
# installed build line -> what the Enemies tab shows
function ConvertFrom-R2Args($pairs) {
    $has = { param($n) [bool](Get-Arg $pairs $n) }
    $val = { param($n, $d) $a = Get-Arg $pairs $n; if ($a) { "$($a[1])" } else { $d } }
    $e = @{
        Spawns = -not (& $has 'NoSpawns'); Night = -not (& $has 'DayOnly'); Virals = -not (& $has 'NoVirals')
        Following = -not (& $has 'NoFollowing'); AISwap = (& $has 'AISwap')
        FreaksInHarran = (& $has 'FreaksInHarran'); MotherInHarran = (& $has 'MotherInHarran'); FollowingArchive = (& $has 'FollowingArchive')
        HellraidFollowing = (& $has 'HellraidFollowing')
        Freaks = @{ 'None' = 'Off'; 'Freaks' = 'Freaks'; 'Ultra' = 'Freaks + Ultras' }[(& $val 'Freaks' 'Ultra')]
        UIColours = (& $val 'UIColours' 'Off'); UIIcons = (& $has 'UIIcons')
    }
    if (-not $e.Freaks) { $e.Freaks = 'Freaks + Ultras' }
    $off = @((& $val 'Exclude' '') -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    if ($e.Spawns -and $script:EnemyGroups) {
        foreach ($grp in $script:EnemyGroups.Keys) { $sw = Get-GroupSwitch $grp; if ($sw -and -not (& $has $sw)) { $off += @($script:EnemyGroups[$grp].Keys) } }
    }
    $e.Exclude = @($off | Select-Object -Unique)
    $e
}
# what the Enemies tab shows -> build options (same rules as the 2.0 menu)
function ConvertTo-R2Args($e) {
    $a = New-Object Collections.ArrayList
    if (-not $e.Spawns) { [void]$a.Add(@('NoSpawns', $null)) }
    else {
        if (-not $e.Night) { [void]$a.Add(@('DayOnly', $null)) }
        if (-not $e.Virals) { [void]$a.Add(@('NoVirals', $null)) }
        if ($e.FreaksInHarran) { [void]$a.Add(@('FreaksInHarran', $null)) }
        if ($e.MotherInHarran) { [void]$a.Add(@('MotherInHarran', $null)) }
        if ($e.FollowingArchive) { [void]$a.Add(@('FollowingArchive', $null)) }
        foreach ($grp in $script:EnemyGroups.Keys) {
            $sw = Get-GroupSwitch $grp
            if ($sw -and @($script:EnemyGroups[$grp].Keys | Where-Object { $e.Exclude -notcontains $_ }).Count) {
                [void]$a.Add(@($sw, $null))
                if ($sw -eq 'Hellraid' -and $e.HellraidFollowing -and $e.Following) { [void]$a.Add(@('HellraidFollowing', $null)) }
            }
        }
        [void]$a.Add(@('Freaks', @{ 'Off' = 'None'; 'Freaks' = 'Freaks'; 'Freaks + Ultras' = 'Ultra' }[$e.Freaks]))
        if ($e.Exclude.Count) { [void]$a.Add(@('Exclude', ($e.Exclude -join ','))) }
    }
    if (-not $e.Following) { [void]$a.Add(@('NoFollowing', $null)) }
    if ($e.AISwap) { [void]$a.Add(@('AISwap', $null)) }
    [void]$a.Add(@('UIColours', $e.UIColours))
    if ($e.UIIcons -and $e.UIColours -ne 'Off') { [void]$a.Add(@('UIIcons', $null)) }
    , $a
}
function Format-Args($pairs) {
    (@($pairs | Where-Object { $_[0] -ne 'Seed' } | ForEach-Object {
        if ($null -eq $_[1]) { "-$($_[0])" }
        elseif ($_[0] -eq 'Exclude') { "-Exclude " + ((@("$($_[1])" -split ',' | Where-Object { $_ }) | Sort-Object -Unique) -join ',') }
        else { "-$($_[0]) $($_[1])" } }) | Sort-Object) -join ' '
}

# What is installed ------------------------------------------------------------------------------------
function Get-HookState([string]$g) {
    $s = @{ Installed = $false; Other = $false; Version = ''; Same = $false }
    $f = Join-Path $g 'winmm.dll'
    if (Test-Path $f) {
        $vi = (Get-Item $f).VersionInfo
        if ($vi.ProductName -eq $product) {
            $s.Installed = $true; $s.Version = $vi.ProductVersion
            if (Test-Path $dll) { $s.Same = (Get-FileHash $f).Hash -eq (Get-FileHash $dll).Hash }
        } else { $s.Other = $true }
    }
    $s
}
function RH([string]$g, [string]$rel) { Join-Path (Join-Path $g 'RandomiserHook') $rel }

# Window -----------------------------------------------------------------------------------------------
$font = New-Object Drawing.Font('Segoe UI', 9)
$bold = New-Object Drawing.Font('Segoe UI', 9, [Drawing.FontStyle]::Bold)
$form = New-Object Windows.Forms.Form -Property @{ Text = 'Script Hook Randomiser'; ClientSize = New-Object Drawing.Size(580, 760); FormBorderStyle = 'FixedDialog'; MaximizeBox = $false; StartPosition = 'CenterScreen'; Font = $font }
$tip = New-Object Windows.Forms.ToolTip -Property @{ AutoPopDelay = 30000; InitialDelay = 300 }
function Add-To($parent, $ctl, [int]$x, [int]$y, [int]$w, [int]$h, [string]$help) {
    $ctl.Location = New-Object Drawing.Point($x, $y); $ctl.Size = New-Object Drawing.Size($w, $h)
    if ($help) { $tip.SetToolTip($ctl, $help) }
    $parent.Controls.Add($ctl); $ctl
}
function New-Check($parent, [string]$text, [int]$x, [int]$y, [string]$help, [int]$w = 0) {
    if (-not $w) { $w = $parent.ClientSize.Width - $x - 10 }
    Add-To $parent (New-Object Windows.Forms.CheckBox -Property @{ Text = $text }) $x $y $w 22 $help
}
function New-Group($parent, [string]$text, [int]$y, [int]$h) {
    Add-To $parent (New-Object Windows.Forms.GroupBox -Property @{ Text = $text; Font = $bold }) 8 $y 532 $h ''   # tab pages are 548 wide (their ClientSize is only right once shown)
}
# group boxes use the bold font for their title; their contents use the normal one
function Set-Normal($ctl) { foreach ($c in $ctl.Controls) { $c.Font = $font } }
function New-Note($parent, [string]$text, [int]$x, [int]$y, [int]$w, [int]$h, $colour = $noteColour) {
    Add-To $parent (New-Object Windows.Forms.Label -Property @{ Text = $text; ForeColor = $colour }) $x $y $w $h ''
}

# top: game folder, status, the hook itself
[void](Add-To $form (New-Object Windows.Forms.Label -Property @{ Text = 'Dying Light folder:' }) 12 15 110 20 '')
$gameBox = Add-To $form (New-Object Windows.Forms.TextBox -Property @{ Text = $game; TabStop = $false }) 124 12 356 22 ''
$browse  = Add-To $form (New-Object Windows.Forms.Button -Property @{ Text = 'Browse...' }) 488 11 80 25 ''
$status  = Add-To $form (New-Object Windows.Forms.Label) 12 42 556 34 ''
$cHook   = New-Check $form 'Install the Script Hook (winmm.dll in the game folder)' 12 78 "Loads the Script Hook with the game. Untick to remove it; the game then runs as normal.`nThe Script Hook options on every tab only work while it is installed." 556
$cHook.Font = $bold

$tabs = Add-To $form (New-Object Windows.Forms.TabControl -Property @{ Padding = New-Object Drawing.Point(12, 4) }) 12 106 556 420 ''
function New-Tab([string]$t) { $p = New-Object Windows.Forms.TabPage -Property @{ Text = $t; UseVisualStyleBackColor = $true }; $tabs.TabPages.Add($p); $p }
$tEnemies = New-Tab 'Enemies'
$tLoot    = New-Tab 'Loot and items'
$tXp      = New-Tab 'XP'
$tLook    = New-Tab 'UI and dialogue'
$tFixes   = New-Tab 'Fixes'
$tBonus   = New-Tab 'Bonus'

# --- Enemies tab
$gSpawn = New-Group $tEnemies 'Spawns (2.0 randomiser)' 8 226
$r2Info = New-Note $gSpawn '' 12 22 510 34
$cSpawns = New-Check $gSpawn 'Randomise noise / viral spawns' 12 58 'Biters and virals from spawn points become random specials and humans.' 250
$cFol    = New-Check $gSpawn 'Randomise The Following too' 270 58 'The Following DLC map: its spawns, street crowds and loot. Untick to leave The Following as normal and only randomise Harran.' 250
$cNight  = New-Check $gSpawn 'Night spawns too' 30 82 'Also randomise the night biters.' 232
$cVirals = New-Check $gSpawn 'Virals too' 270 82 'Also replace virals, including the ones loud noises call in.' 250
$cAI     = New-Check $gSpawn 'Random enemy AI (experimental)' 12 108 "Each enemy type keeps its body but gets the behaviour of another enemy with the same body shape, rolled from the seed: a Goon that acts like a biter, a viral that acts like a Suicider. Harran's regular biters, virals and specials; the Mother, ghosts, Freaks, Hellraid and event enemies keep their own AI." 500
$bPool   = Add-To $gSpawn (New-Object Windows.Forms.Button) 12 136 510 28 'Choose exactly which enemies can spawn: specials, variants, Bolters, GRE operatives, Tahir, event enemies, friendly NPCs, Freaks, Ultras, Hellraid, the Mother and ghosts.'
$r2Warn  = New-Note $gSpawn 'Changes here re-install the 2.0 randomiser (DW\Data3.pak) when you press Apply, with the same seed and all its other choices, so its loot and shop rolls stay the same. Takes about a minute.' 12 172 510 46
Set-Normal $gSpawn

$gHookEn = New-Group $tEnemies 'Script Hook' 238 150
$cEnc    = New-Check $gHookEn 'Random encounter enemies (rolled every encounter)' 12 22 "Every enemy an encounter spawns is rolled fresh each time: bandits become other bandits or human-shaped specials (Goons, Gas Tanks, Running Bombers, virals), encounter zombies anything from that list plus Demolishers, Toads, Bombers and more. The survivors you help and escort are never changed."
$cCrowds = New-Check $gHookEn 'Varied crowds (zombies with the Biter body)' 12 48 "Every zombie in the street crowds becomes a random zombie with exactly the same body as the one it replaces: police, soldier, worker and Rais-gang Biters, burning, poison, blister and stinger Biters, night walkers, the Plants vs Zombies buckethead and conehead zombies, the half-size Goomba from the Mario easter egg, and more. Men stay men and women stay women.`nBuilt from what 2.0 installed. Needs the 2.0 Crowds option set to Off."
$cCrowdSpecials = New-Check $gHookEn '+ special infected in crowds' 30 72 "Adds special infected and virals with their own bodies to the varied crowds, about a third of the male crowd: Goons (normal, hammer, hazmat, fireman, blistered), Toads, Demolishers (normal, blistered, black-masked, prison, military), Bombers, Suiciders, Volatiles (normal, super, smaller, blistered, Halloween), virals (normal, burning, toxic, blistered, Rais) and the day Bolter. Female crowd slots get the Screamer and female virals. They now keep their own size. May glitch."
$crowdNote = New-Note $gHookEn 'Varied crowds need the 2.0 Street crowds option set to Biter (vanilla).' 30 96 480 18
$cSafe   = New-Check $gHookEn 'Random lying zombies (safe zones, Goon areas...)' 12 118 "The zombies lying on the floor that get up when you come near become random zombies, rolled fresh each time one spawns: police, soldier, worker, burning, poison, blister and night walker zombies, buckethead and conehead zombies and more.`nThat covers the ones in safe zones you haven't claimed yet, Goon areas, airdrop arenas and some quest spots. Safe zones themselves work as normal.`nEach change is written to randomiser_hook.log (lines starting Lying zombie)." 500
Set-Normal $gHookEn

# --- Loot and items tab
$gLoot = New-Group $tLoot 'Loot and items (Script Hook)' 8 290
$cLoot   = New-Check $gLoot 'Loot can be anything' 12 24 "Every time the game fills a container, body or plant, it rolls from a random loot list instead of that container's own. Rolled fresh every time. Quest, challenge, vehicle-part and Bozak loot is left alone."
$cItems  = New-Check $gLoot 'Any item at all' 12 50 "Every loot item is rolled from the game's whole item table, including items no loot list ever gives. Quest items, keys and test items are left out. The full table is written to randomiser_items.txt in the game folder."
$cPlaced = New-Check $gLoot 'Items lying around the world are random' 12 76 "Weapons on the ground, valuables and crafting parts on shelves, and every other item placed in the world, become a random item from the whole item table. They re-roll each time an area loads. Quest items, keys and collectables are kept."
$cShops  = New-Check $gLoot 'Random shop and Quartermaster stock' 12 102 "Every time a shop or the Quartermaster stocks up, each item is rolled from the game's whole item table. The grappling hook, UV light, flashlight and lockpicks are kept. Still a little glitchy."
$cRewards = New-Check $gLoot 'Random quest rewards (items and tiers, every launch)' 12 128 "Every item a quest or side quest rewards is a random item from the whole item table, with a random tier, rolled every time you start the game. Cash rewards pay half to double. XP is never changed."
$cRolls  = New-Check $gLoot 'Truly random loot rolls' 12 154 "Gives every game thread that never sets up its random numbers a fresh random start, so its rolls differ every time you start the game instead of repeating."
$cWeapons = New-Check $gLoot 'Random weapon tiers and stats (+ elemental mods)' 12 180 "Every weapon found in loot, on bodies or lying in the world gets a random tier (white to orange) and a random level around the game's, so its damage, durability and sell price vary. Some also come with a random elemental mod (poison, bleeding, shock, burning or impact), applied the way the game crafts a mod blueprint onto a weapon."
[void](Add-To $gLoot (New-Object Windows.Forms.Label -Property @{ Text = 'Chance of an elemental mod:' }) 30 210 180 20 '')
$nElem = Add-To $gLoot (New-Object Windows.Forms.NumericUpDown -Property @{ Minimum = 0; Maximum = 100; Increment = 5; Value = 25 }) 212 207 60 24 'Percent of those weapons that get a random elemental mod. 0 = never.'
[void](Add-To $gLoot (New-Object Windows.Forms.Label -Property @{ Text = '%' }) 276 210 30 20 '')
[void](Add-To $gLoot (New-Object Windows.Forms.Label -Property @{ Text = 'Stat range:' }) 312 210 70 20 '')
$cbRange = Add-To $gLoot (New-Object Windows.Forms.ComboBox -Property @{ DropDownStyle = 'DropDownList' }) 384 207 120 24 "How far weapon stats can go.`nVanilla: the game's own limits (only tier and level are random).`nLoose: every single weapon gets its own damage, durability and sell price, each x0.5 to x3; repair limits x0.5 to x3.`nWild: x0.2 to x10, any level 1-60, and any repair limit 0-10.`nRepair limits are rolled per weapon type every time a map loads (the game reads them straight from the weapon type).`nRolled in game for each weapon (from its own random seed), and kept for good: a weapon keeps its numbers after saving and loading."
$cbRange.Items.AddRange([string[]]@('Vanilla', 'Loose', 'Wild')); $cbRange.SelectedItem = 'Wild'
[void](New-Note $gLoot 'Back up your save before trying these.' 12 250 500 20 $warnColour)
Set-Normal $gLoot

# --- XP tab (0.26.0)
$xpRanges = [ordered]@{ 'Mild' = @('0.5', '2', 'half to double'); 'Medium' = @('0.25', '4', 'a quarter to 4 times'); 'Wild' = @('0.1', '10', 'a tenth to 10 times') }
$gXp = New-Group $tXp 'Random XP (Script Hook)' 8 170
$cXp = New-Check $gXp 'Random XP' 12 24 "Every time you earn XP, the amount is multiplied by a random number, rolled fresh each time.`nCovers Power, Agility, Survivor (quest rewards too), Driver and Legend XP. The XP shown on screen is the amount you really get.`nXP lost when you die is not changed.`nEach change is written to randomiser_hook.log (lines starting XP)."
[void](Add-To $gXp (New-Object Windows.Forms.Label -Property @{ Text = 'How random:' }) 30 55 80 20 '')
$cbXp = Add-To $gXp (New-Object Windows.Forms.ComboBox -Property @{ DropDownStyle = 'DropDownList' }) 112 52 210 24 "Half of the rolls are below the normal amount and half are above.`nThe big rolls add more than the small ones take away, so you level up faster overall, most of all on Wild."
foreach ($k in $xpRanges.Keys) { [void]$cbXp.Items.Add("${k}: $($xpRanges[$k][2])") }
$cbXp.SelectedIndex = 1
[void](New-Note $gXp 'You keep the XP you earn, also after turning this off. Back up your save first if you want to be able to go back. Quest screens show the normal reward; the roll happens when it is paid.' 12 88 500 70)
Set-Normal $gXp
# --- UI and dialogue tab
$gUi = New-Group $tLook 'UI colours' 8 236
[void](Add-To $gUi (New-Object Windows.Forms.Label -Property @{ Text = 'Random colours (2.0):' }) 12 27 140 20 '')
$uiRandom = Add-To $gUi (New-Object Windows.Forms.ComboBox -Property @{ DropDownStyle = 'DropDownList' }) 156 24 150 24 "The 2.0 randomiser's random interface colours, rolled from its seed. Accents: every coloured part moves to a random colour. Everything: white and grey text too.`nChanging this re-installs 2.0 when you press Apply (same seed, so its loot and shops stay the same)."
$uiRandom.Items.AddRange([string[]]@('Off', 'Accents', 'Everything'))
$cUiIcons = New-Check $gUi 'Icons too' 320 24 "Also colours the HUD, radar and map icons. With random colours (2.0) it also recolours map areas and elemental effects; with Rainbow every icon gets a rainbow colour.`nFor custom colours, pick an icon colour in the colour window instead." 200
$cUiRainbow = New-Check $gUi 'Rainbow (every part of every screen a different colour)' 12 90 "Every coloured part and all the white text take the colours of the rainbow, one after another across each screen, so the HUD and menus show the whole spectrum. Tick Icons too to colour the icons as well. The colours stay put (they don't cycle: the game's own code drives the screen animations). Built into RandomiserHook\ui_colours.pak.`nNot available while random colours are on." 500
$cUiCustom = New-Check $gUi 'Custom colours (choose your own)' 12 64 "Your own colours for the interface, picked in the colour window. Built into RandomiserHook\ui_colours.pak.`nNot available while random colours are on: turn random colours Off first." 260
$bUiPick  = Add-To $gUi (New-Object Windows.Forms.Button -Property @{ Text = 'Choose colours...' }) 280 62 140 26 'Opens the colour window.'
# On hold (27 Nov): in game the layer drew as an opaque purple panel behind the menu buttons only (the alpha and the
# full-screen size weren't honoured), so the option is hidden and Apply never adds it. make_ui_colours -AnimatedMenu stays.
$cUiAnim = New-Check $gUi 'Animated rainbow on the main menu (experimental)' 12 116 "The main menu gets a see-through colour layer behind its buttons that keeps cycling through the rainbow while the menu is open. Works on its own or with any of the options above. Added to the main menu screen only: the game's own animations drive every other screen." 500
$uiSwatches = Add-To $gUi (New-Object Windows.Forms.FlowLayoutPanel -Property @{ WrapContents = $true }) 30 142 490 48 ''
$uiNote = New-Note $gUi '' 30 194 490 32
Set-Normal $gUi

$gDlg = New-Group $tLook 'Dialogue from anywhere (Script Hook)' 252 132
$rDlgOff  = Add-To $gDlg (New-Object Windows.Forms.RadioButton -Property @{ Text = 'Off' }) 12 24 70 22 'Dialogue as the game (or the 2.0 Dialogue option) has it.'
$rDlgAny  = Add-To $gDlg (New-Object Windows.Forms.RadioButton -Property @{ Text = 'Any line, any speaker' }) 90 24 400 22 'Every recorded line can come up anywhere: anyone can say anything. Harran gets lines from any base-game map (and the DLCs with the option below), the DLC maps from base-game maps and their own DLC, so every line keeps its voice.'
$rDlgSame = Add-To $gDlg (New-Object Windows.Forms.RadioButton -Property @{ Text = 'Same speaker (Jade only says Jade lines, from anywhere)' }) 12 48 480 22 'Every character says their own lines, picked from every map.'
$cDlgDlc  = New-Check $gDlg 'DLC voices in Harran (The Following, Bozak Horde, Hellraid)' 12 74 "Harran and its interiors also load the DLC voice banks, so their lines can come up there too: about 2,500 from The Following, 134 from the Bozak Horde and 234 from Hellraid.`nCosts about 400 MB more memory and a slower load on every Harran map. Bozak and Hellraid lines have no lip-sync (mouths don't move).`nOnly the DLCs you have installed are added." 500
$rDlgOff.Add_CheckedChanged({ $cDlgDlc.Enabled = -not $rDlgOff.Checked })
[void](New-Note $gDlg 'Rolled in game: every line is picked at random when it plays, from lines that have a voice on that map. Overrides the 2.0 Dialogue option while on.' 30 100 490 28)
Set-Normal $gDlg

# --- Fixes tab
$gFix = New-Group $tFixes 'Fixes' 8 124
$cMapFix = New-Check $gFix 'DLC map fix (Prison, Hellraid, Be the Zombie, The Following)' 12 24 "Stops the crashes on the DLC side maps (Prison, Hellraid, the Be the Zombie tutorial, the Bozak Horde stadium, the challenge maps) and when loading The Following, when 2.0 adds DLC enemies to the spawn lists.`nBuilt from what 2.0 installed: rebuilt at every Apply. Known: going back to the main menu from the Slums / Harran crashes the game."
[void](New-Note $gFix 'Known problem: with the DLC map fix on, the game crashes when you go back to the main menu from the Slums / Harran. Quit to the desktop from there instead.' 30 48 490 36 $warnColour)
$cQuick  = New-Check $gFix 'Quick exit (close the game instantly when quitting)' 12 90 'When you quit to the desktop, the game closes as soon as it has written its end-of-session lines, instead of tearing everything down. Skips the shutdown crash some setups get.'
Set-Normal $gFix

# --- Bonus tab
$gBonus = New-Group $tBonus 'Loading (Script Hook)' 8 58
$cInstant = New-Check $gBonus 'Instant loading (skip the engine''s loading wait)' 12 24 "Loads maps faster by skipping a wait loop in the engine's loading code: the same one-byte change as the 'instant loading' mod (credit to its author), done by the Script Hook, so that mod's dinput8.dll and .asi aren't needed. If loading ever looks broken (missing textures, falling through the world), untick it."
Set-Normal $gBonus
$gFov = New-Group $tBonus 'Field of view (Script Hook)' 74 132
[void](Add-To $gFov (New-Object Windows.Forms.Label -Property @{ Text = 'Extra FOV on top of the game''s own setting:' }) 12 28 270 20 '')
$nFov = Add-To $gFov (New-Object Windows.Forms.NumericUpDown -Property @{ Minimum = 0; Maximum = 60; Increment = 5 }) 286 25 60 24 "Degrees added to the camera's field of view, on top of the FOV slider in the game's options (its maximum is 72). 0 = off.`nAiming down sights and scopes still zoom: only normal views (40 to 120 degrees) are widened."
[void](Add-To $gFov (New-Object Windows.Forms.Label -Property @{ Text = 'degrees' }) 352 28 80 20 '')
$cFovCut = New-Check $gFov 'Also in cutscenes (and other engine cameras)' 12 58 "Also widens the cameras the engine runs itself, which includes the in-engine cutscenes."
[void](New-Note $gFov 'Widen the game''s own slider to its maximum first. Very wide views stretch the edges of the screen.' 12 86 500 36)
Set-Normal $gFov

$gDkms = New-Group $tBonus 'In-game settings (DK_ModSettings)' 214 84
$cDkms = New-Check $gDkms 'Show the Script Hook Randomiser tab in the Mod Settings mod' 12 24 "Adds a Script Hook Randomiser tab to the pause menu's MOD SETTINGS screen, where you can change FOV, weapon and loot options while playing.`nUntick to hide the tab. Your settings stay as they are."
$dkmsNote = New-Note $gDkms '' 12 52 500 20
Set-Normal $gDkms

# bottom: buttons and output
$apply = Add-To $form (New-Object Windows.Forms.Button -Property @{ Text = 'Apply'; Font = $bold }) 12 536 90 32 ''
$logs  = Add-To $form (New-Object Windows.Forms.Button -Property @{ Text = 'Open game folder' }) 110 536 124 32 'Opens the game folder: randomiser_hook.log and any randomiser_crash_*.log reports are there.'
$help  = Add-To $form (New-Object Windows.Forms.Button -Property @{ Text = 'Read me' }) 242 536 70 32 ''
$uninst = Add-To $form (New-Object Windows.Forms.Button -Property @{ Text = 'Uninstall...' }) 320 536 90 32 "Removes the Script Hook from the game folder: winmm.dll (only if it's the Script Hook's) and the RandomiserHook folder with all its options. Asks first, and whether to remove its log and crash report files too. Everything goes to the Recycle Bin.`nThe 2.0 files this menu made are removed too. A 2.0 randomiser you installed yourself isn't touched: uninstall it from its own menu."
$export = Add-To $form (New-Object Windows.Forms.Button -Property @{ Text = 'Export (experimental)' }) 418 536 150 32 "Makes a zip with your DW\Data3.pak to send to a friend. The game only lets you play together when both of you have the same file.`nIt exports what is in the game folder now, so press Apply first if you changed something.`nExperimental: not tested with two players yet."
$out = Add-To $form (New-Object Windows.Forms.TextBox -Property @{ Multiline = $true; ReadOnly = $true; ScrollBars = 'Vertical'; Font = New-Object Drawing.Font('Consolas', 8.5) }) 12 576 556 172 ''

function Say([string]$t) { $out.AppendText($t + "`r`n"); [Windows.Forms.Application]::DoEvents() }

# Enemy spawn pool window (the same list and options as the 2.0 menu) ----------------------------------
$script:en = $null          # what the Enemies tab shows (from the installed Data3.pak, then the user's changes)
$script:installed2 = $null  # the installed build options
function Update-PoolText {
    if (-not $script:en) { $bPool.Text = 'Enemy spawn pool selection...'; return }
    $bPool.Text = 'Enemy spawn pool selection...' + $(if ($script:en.Exclude.Count) { "  ($($script:en.Exclude.Count) off)" })
}
$bPool.Add_Click({
    $e = $script:en
    $dlg = New-Object Windows.Forms.Form -Property @{ Text = 'Enemy spawn pool selection'; ClientSize = New-Object Drawing.Size(424, 800); FormBorderStyle = 'FixedDialog'; MaximizeBox = $false; MinimizeBox = $false; StartPosition = 'CenterParent'; Font = $font }
    $note = Add-To $dlg (New-Object Windows.Forms.Label -Property @{ Text = 'Click + to see a group''s enemies. Ticked enemies can spawn. Freaks, Ultras, the Mother, ghosts and the big military viral in Harran need the options under the list.' }) 12 10 400 48 ''
    $tree = Add-To $dlg (New-Object Windows.Forms.TreeView -Property @{ CheckBoxes = $true; Font = $bold; ItemHeight = 22; ShowPlusMinus = $true }) 12 60 400 470 ''
    foreach ($g in $script:EnemyGroups.Keys) {
        $gn = $tree.Nodes.Add($g)
        foreach ($p in $script:EnemyGroups[$g].Keys) { $n = $gn.Nodes.Add($script:EnemyGroups[$g][$p]); $n.Tag = $p; $n.NodeFont = $font; $n.Checked = $e.Exclude -notcontains $p }
        $gn.Checked = [bool]($gn.Nodes | Where-Object { $_.Checked })
    }
    $tree.CollapseAll()
    $tree.Add_AfterCheck({ param($s, $ev)
        if ($ev.Action -eq 'Unknown') { return }
        if ($ev.Node.Tag) { $ev.Node.Parent.Checked = [bool]($ev.Node.Parent.Nodes | Where-Object { $_.Checked }) }
        else { foreach ($c in $ev.Node.Nodes) { $c.Checked = $ev.Node.Checked } }
    })
    $hasDlc = Test-Path (Join-Path $gameBox.Text.Trim() 'DW_DLC17')
    $fih = New-Check $dlg 'Freaks of Nature in Harran' 12 538 'Lets the ticked Freaks, Ultras and the GRE Goon spawn in Harran. Needs The Following.' 400
    $mih = New-Check $dlg 'The Mother and ghosts in Harran' 12 562 'Lets the ticked Mother forms and ghosts spawn in Harran too. Every Harran map then also loads The Following''s final-boss archive (about 430 MB). Needs The Following.' 400
    $fa  = New-Check $dlg 'Big military viral in Harran (2.2 GB archive, no human ghost)' 12 586 'Lets the ticked big military viral spawn in Harran with its real look. Every Harran map then also loads The Following''s main archive (2.2 GB). Needs The Following.' 400
    [void](Add-To $dlg (New-Object Windows.Forms.Label -Property @{ Text = 'Freaks in The Following' }) 12 616 150 20 '')
    $fr  = Add-To $dlg (New-Object Windows.Forms.ComboBox -Property @{ DropDownStyle = 'DropDownList' }) 170 613 242 24 'Which of the ticked Freaks and Ultras can spawn on The Following''s map.'
    $fr.Items.AddRange([string[]]@('Off', 'Freaks', 'Freaks + Ultras')); $fr.SelectedItem = $e.Freaks
    $hf  = New-Check $dlg 'Hellraid enemies in The Following too' 12 642 'Lets the ticked Hellraid enemies spawn on The Following''s map too (2.0 edits The Following''s DataDLC17_2.pak and keeps a backup).' 400
    [void](Add-To $dlg (New-Object Windows.Forms.Label -Property @{ Text = 'Hellraid enemies, the Mother and ghosts in Harran and the big military viral in Harran make every map load an extra DLC archive: the DLC map fix on the Fixes tab keeps the side maps from crashing.'; ForeColor = $warnColour }) 12 670 400 64 '')
    foreach ($c in $fih, $mih, $fa, $fr, $hf) { $c.Enabled = $hasDlc }
    $hf.Enabled = $hasDlc -and $cFol.Checked; $fr.Enabled = $hasDlc -and $cFol.Checked
    $fih.Checked = $e.FreaksInHarran; $mih.Checked = $e.MotherInHarran; $fa.Checked = $e.FollowingArchive; $hf.Checked = $e.HellraidFollowing
    $setAll = { param($on) foreach ($gn in $tree.Nodes) { $gn.Checked = $on; foreach ($c in $gn.Nodes) { $c.Checked = $on } } }
    $allOn  = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'All on' }) 12 756 80 30 ''
    $allOff = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'All off' }) 98 756 80 30 ''
    $ok     = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'OK'; DialogResult = 'OK' }) 246 756 80 30 ''
    $cancel = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'Cancel'; DialogResult = 'Cancel' }) 332 756 80 30 ''
    $allOn.Add_Click({ & $setAll $true }); $allOff.Add_Click({ & $setAll $false })
    $dlg.AcceptButton = $ok; $dlg.CancelButton = $cancel
    if ($dlg.ShowDialog($form) -eq 'OK') {
        $e.Exclude = @(foreach ($gn in $tree.Nodes) { foreach ($c in $gn.Nodes) { if (-not $c.Checked) { $c.Tag } } })
        $e.FreaksInHarran = $fih.Checked; $e.MotherInHarran = $mih.Checked; $e.FollowingArchive = $fa.Checked; $e.HellraidFollowing = $hf.Checked; $e.Freaks = "$($fr.SelectedItem)"
        Update-PoolText; Update-R2Note
    }
    $dlg.Dispose()
})

# Custom UI colour window ------------------------------------------------------------------------------
function Update-Swatches {
    $uiSwatches.Controls.Clear()
    foreach ($k in $UiGroups.Keys) {
        if (-not $script:uiCustom.Contains($k)) { continue }
        $l = New-Object Windows.Forms.Label -Property @{ Text = $UiGroups[$k][0]; AutoSize = $true; Padding = New-Object Windows.Forms.Padding(0, 3, 8, 0) }
        $sw = New-Object Windows.Forms.Panel -Property @{ Size = New-Object Drawing.Size(18, 18); BorderStyle = 'FixedSingle'; BackColor = [Drawing.ColorTranslator]::FromHtml($script:uiCustom[$k]); Margin = New-Object Windows.Forms.Padding(3, 3, 2, 3) }
        $uiSwatches.Controls.Add($sw); $uiSwatches.Controls.Add($l)
    }
    if (-not $script:uiCustom.Count) { $uiSwatches.Controls.Add((New-Object Windows.Forms.Label -Property @{ Text = 'No colours chosen yet.'; AutoSize = $true; ForeColor = $noteColour; Padding = New-Object Windows.Forms.Padding(0, 3, 0, 0) })) }
}
$bUiPick.Add_Click({
    $dlg = New-Object Windows.Forms.Form -Property @{ Text = 'Custom UI colours'; ClientSize = New-Object Drawing.Size(470, 396); FormBorderStyle = 'FixedDialog'; MaximizeBox = $false; MinimizeBox = $false; StartPosition = 'CenterParent'; Font = $font }
    [void](Add-To $dlg (New-Object Windows.Forms.Label -Property @{ Text = 'Tick a part of the interface and click its colour to change it. Unticked parts keep the game''s colours. Each part keeps its own light and dark shades, so only the colour changes.' }) 12 10 446 48 '')
    $rows = @{}
    $y = 64
    foreach ($k in $UiGroups.Keys) {
        $cb = New-Check $dlg $UiGroups[$k][0] 12 ($y + 2) $UiGroups[$k][1] 200
        $col = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ FlatStyle = 'Flat'; Text = '' }) 220 $y 90 26 'Click to pick a colour.'
        $hex = Add-To $dlg (New-Object Windows.Forms.Label -Property @{ ForeColor = $noteColour }) 318 ($y + 5) 70 20 ''
        $start = if ($script:uiCustom.Contains($k)) { $script:uiCustom[$k] } else { $UiGroups[$k][2] }
        $col.BackColor = [Drawing.ColorTranslator]::FromHtml($start); $hex.Text = $start
        $cb.Checked = $script:uiCustom.Contains($k)
        $col.Tag = @{ Box = $cb; Hex = $hex }
        $col.Add_Click({ param($s)
            $cd = New-Object Windows.Forms.ColorDialog -Property @{ Color = $s.BackColor; FullOpen = $true; AnyColor = $true }
            if ($cd.ShowDialog() -eq 'OK') {
                $s.BackColor = $cd.Color
                $s.Tag.Hex.Text = '#{0:x2}{1:x2}{2:x2}' -f $cd.Color.R, $cd.Color.G, $cd.Color.B
                $s.Tag.Box.Checked = $true
            }
        })
        $rows[$k] = @{ Box = $cb; Hex = $hex }
        $y += 34
    }
    $reset  = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'Untick all' }) 12 352 100 30 ''
    $ok     = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'OK'; DialogResult = 'OK' }) 292 352 80 30 ''
    $cancel = Add-To $dlg (New-Object Windows.Forms.Button -Property @{ Text = 'Cancel'; DialogResult = 'Cancel' }) 378 352 80 30 ''
    $reset.Add_Click({ foreach ($r in $rows.Values) { $r.Box.Checked = $false } })
    $dlg.AcceptButton = $ok; $dlg.CancelButton = $cancel
    if ($dlg.ShowDialog($form) -eq 'OK') {
        $script:uiCustom = [ordered]@{}
        foreach ($k in $UiGroups.Keys) { if ($rows[$k].Box.Checked) { $script:uiCustom[$k] = $rows[$k].Hex.Text } }
        if ($script:uiCustom.Count) { $cUiCustom.Checked = $true }
        Update-Swatches
    }
    $dlg.Dispose()
})

# What ui_colours.pak is: "custom", "rainbow", "rainbow icons", or "" (none). Older paks had no mode file: custom.
function Get-UiPakMode([string]$pak) {
    if (-not (Test-Path $pak)) { return '' }
    try {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $z = [IO.Compression.ZipFile]::OpenRead($pak)
        try { $e = $z.GetEntry('ui_colours_mode.txt'); if (-not $e) { return 'custom' }; $rd = New-Object IO.StreamReader($e.Open()); $m = $rd.ReadToEnd().Trim(); $rd.Dispose(); $m } finally { $z.Dispose() }
    } catch { 'custom' }
}

# Keeping the window consistent ------------------------------------------------------------------------
function Update-R2Note {
    if (-not $script:en -or $script:loading) { return }
    if ($script:standalone) {
        $r2Warn.ForeColor = $noteColour
        $r2Warn.Text = if (-not (Test-WantsR2)) { 'Nothing from 2.0 is ticked, so Apply leaves the game''s spawns as they are.' }
                       else { 'Apply makes the 2.0 files (DW\Data3.pak) with these options, so you don''t need the 2.0 randomiser. Takes a few seconds, up to about a minute with more options on.' }
        return
    }
    $changed = (Format-Args (Get-NewR2Args)) -ne (Format-Args ($script:installed2 | Where-Object { $Managed -contains $_[0] }))
    $r2Warn.ForeColor = if ($changed) { $warnColour } else { $noteColour }
    $r2Warn.Text = if ($changed) { 'Changed: Apply will re-install the 2.0 randomiser (DW\Data3.pak) with these settings, the same seed and all its other choices, so its loot and shop rolls stay the same. Takes about a minute.' }
                   else { 'Changes here re-install the 2.0 randomiser (DW\Data3.pak) when you press Apply, with the same seed and all its other choices, so its loot and shop rolls stay the same.' }
}
# anything ticked that needs a Data3.pak
function Test-WantsR2 { $cSpawns.Checked -or $cAI.Checked -or "$($uiRandom.SelectedItem)" -ne 'Off' }
function Get-NewR2Args {
    $e = $script:en.Clone()
    $e.Spawns = $cSpawns.Checked; $e.Night = $cNight.Checked; $e.Virals = $cVirals.Checked; $e.Following = $cFol.Checked; $e.AISwap = $cAI.Checked
    $e.UIColours = "$($uiRandom.SelectedItem)"; $e.UIIcons = $cUiIcons.Checked
    ConvertTo-R2Args $e
}
function Sync-Controls {
    $ok = Test-Game $gameBox.Text.Trim()
    $r2 = $ok -and [bool]$script:en
    foreach ($c in $cSpawns, $cFol, $cAI, $uiRandom) { $c.Enabled = $r2 }
    $cFol.Enabled = $r2 -and (Test-Path (Join-Path $gameBox.Text.Trim() 'DW_DLC17'))
    foreach ($c in $cNight, $cVirals, $bPool) { $c.Enabled = $r2 -and $cSpawns.Checked }
    $cUiIcons.Enabled = ($r2 -and "$($uiRandom.SelectedItem)" -ne 'Off') -or ($cUiRainbow.Checked -and $cUiRainbow.Enabled)
    # custom colours only while the 2.0 random colours are off
    $randomOn = $r2 -and "$($uiRandom.SelectedItem)" -ne 'Off'
    $cUiCustom.Enabled = $ok -and -not $randomOn
    $bUiPick.Enabled = $ok -and -not $randomOn
    $cUiRainbow.Enabled = $ok -and -not $randomOn
    $uiSwatches.Enabled = $cUiCustom.Enabled
    if ($randomOn) { $cUiCustom.Checked = $false; $cUiRainbow.Checked = $false }
    $uiNote.ForeColor = $noteColour
    $uiNote.Text = if ($randomOn) { 'Custom colours are off while random colours are on. Set random colours to Off to use your own.' }
                   elseif ($cUiRainbow.Checked) { 'Rainbow colours are built when you press Apply (about 7 seconds).' }
                   elseif (-not $r2) { 'Random colours can''t be used: see the note on the Enemies tab.' }
                   else { 'Custom colours are built when you press Apply.' }
    $cCrowdSpecials.Enabled = $ok -and $cCrowds.Checked
    $hasDkms = $ok -and (Test-Path (Join-Path $gameBox.Text.Trim() 'DK_ModSettings.asi'))
    $cDkms.Enabled = $hasDkms
    $dkmsNote.Text = if ($hasDkms) { 'DK_ModSettings is installed. Takes effect the next time the game starts.' } else { 'Needs the DK_ModSettings mod by DK05, which isn''t in this game folder.' }
    Update-R2Note
}

function Update-State {
    $script:loading = $true
    try { Update-StateInner } finally { $script:loading = $false }
    Sync-Controls
}
function Update-StateInner {
    $g = $gameBox.Text.Trim()
    $script:loadedGame = $g
    $ok = Test-Game $g
    $all = @($cUiAnim, $cInstant, $cWeapons, $nElem, $cbRange, $nFov, $cFovCut, $cUiRainbow, $cHook, $cMapFix, $cQuick, $cCrowds, $cCrowdSpecials, $cEnc, $cSafe, $cXp, $cbXp, $cRewards, $rDlgOff, $rDlgAny, $rDlgSame, $cLoot, $cItems, $cPlaced, $cShops, $cRolls)
    foreach ($c in $all) { $c.Enabled = $ok }
    $apply.Enabled = $ok; $logs.Enabled = $ok
    # 2.0 randomiser: its menu file (enemy list) and what the installed Data3.pak was built with
    Import-R2 (Get-R2Dir)
    $script:en = $null; $script:installed2 = $null; $script:standalone = $false
    if ($ok -and -not $script:r2Error) {
        $script:installed2 = Read-Installed2 $g
        if ($script:installed2) {
            $script:en = ConvertFrom-R2Args $script:installed2
            $seed = Get-Arg $script:installed2 'Seed'
            $r2Info.ForeColor = $noteColour
            $r2Info.Text = "2.0 randomiser installed (seed $(if ($seed) { $seed[1] } else { '?' })). These ticks show how it was installed."
        } elseif (Test-VanillaData3 $g) {
            # no 2.0: show the options a first build would use; Apply makes the files
            $script:standalone = $true
            $script:en = ConvertFrom-R2Args $FirstEnemies
            $script:en.Following = Test-Path (Join-Path $g 'DW_DLC17')
            if (Test-Path (RH $g 'r2_off.txt')) { $script:en.Spawns = $false }   # Apply was pressed with all of this off
            $r2Info.ForeColor = $noteColour
            $r2Info.Text = 'The 2.0 randomiser isn''t installed, and you don''t need it: Apply makes its files for you with what you tick here.'
        } else { $r2Info.ForeColor = $warnColour; $r2Info.Text = 'DW\Data3.pak belongs to another mod (or an old randomiser version), so it''s left alone. Remove that mod first to use these options.'; $r2Warn.Text = '' }
    } else { $r2Info.ForeColor = $warnColour; $r2Info.Text = $(if ($script:r2Error) { $script:r2Error } else { '' }) }
    if ($script:en) {
        $cSpawns.Checked = $script:en.Spawns; $cNight.Checked = $script:en.Night; $cVirals.Checked = $script:en.Virals
        $cFol.Checked = $script:en.Following; $cAI.Checked = $script:en.AISwap
        $uiRandom.SelectedItem = $(if (@('Off', 'Accents', 'Everything') -contains $script:en.UIColours) { $script:en.UIColours } else { 'Off' })
        $cUiIcons.Checked = $script:en.UIIcons
    } else { $uiRandom.SelectedItem = 'Off' }
    Update-PoolText
    if (-not $ok) { $status.Text = 'Dying Light was not found in that folder. Pick the folder that has DyingLightGame.exe.'; Sync-Controls; return }
    $h = Get-HookState $g
    $have = if (Test-Path $dll) { (Get-Item $dll).VersionInfo.ProductVersion } else { '(bin\winmm.dll is missing)' }
    $status.Text = if ($h.Other) { "The game folder has a different winmm.dll (another mod). The menu won't replace or remove it.  Menu's hook: $have" }
                   elseif ($h.Installed) { "Script Hook $($h.Version) is installed" + $(if ($h.Same) { ' (up to date).' } else { "; Apply installs $have." }) }
                   else { "Script Hook is not installed.  Menu's hook: $have" }
    $cHook.Checked = $h.Installed; $cHook.Enabled = -not $h.Other
    $cMapFix.Checked = Test-Path (RH $g 'dlc_map_fix.pak')
    $cCrowds.Checked = Test-Path (RH $g 'crowds.txt')
    $cCrowdSpecials.Checked = $cCrowds.Checked -and [bool](Select-String -Path (RH $g 'crowds.txt') -Pattern ' special ' -Quiet)
    # 0.24: rolled in game (dialogue_live.txt: everyone / same); the old Apply-time dialogue_shuffle.pak is retired
    $dlgMode = if (Test-Path (RH $g 'dialogue_live.txt')) { (Get-Content (RH $g 'dialogue_live.txt') -TotalCount 1) } else { '' }
    $rDlgAny.Checked = $dlgMode -eq 'everyone'
    $rDlgSame.Checked = $dlgMode -eq 'same'
    $rDlgOff.Checked = -not ($rDlgAny.Checked -or $rDlgSame.Checked)
    $cSafe.Checked = Test-Path (RH $g 'safezone_zombies.txt')
    $xpFile = RH $g 'xp_random.txt'
    $cXp.Checked = Test-Path $xpFile
    if ($cXp.Checked) {
        $i = 0
        foreach ($k in $xpRanges.Keys) { if (Select-String -Path $xpFile -Pattern "^\s*max\s+$($xpRanges[$k][1])\s*$" -Quiet) { $cbXp.SelectedIndex = $i }; $i++ }
    }
    $cDlgDlc.Checked = (Test-Path (RH $g 'dialogue_live.txt')) -and [bool](Select-String -Path (RH $g 'dialogue_live.txt') -Pattern '^dlc' -Quiet)
    $uiModeLines = @((Get-UiPakMode (RH $g 'Early\ui_colours.pak')) -split "`r?`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    $uiMode = if ($uiModeLines.Count) { $uiModeLines[0] } else { '' }
    $cUiCustom.Checked = $uiMode -eq 'custom'
    $cUiRainbow.Checked = $uiMode -like 'rainbow*'
    if ($uiMode -like 'rainbow*') { $cUiIcons.Checked = $uiMode -like '*icons' }
    $cUiAnim.Checked = $uiModeLines -contains 'animated'
    $cQuick.Checked = Test-Path (RH $g 'quick_exit.txt')
    $cInstant.Checked = Test-Path (RH $g 'instant_loading.txt')
    $cDkms.Checked = (Test-Path (Join-Path $g 'DK_ModSettings.asi')) -and -not (Test-Path (RH $g 'mod_settings_off.txt'))   # on unless turned off
    $fovLines = if (Test-Path (RH $g 'fov.txt')) { @(Get-Content (RH $g 'fov.txt')) } else { @() }
    $fovExtra = 0; foreach ($l in $fovLines) { if ($l -match '^\s*extra\s+([\d.]+)') { $fovExtra = [int][double]$Matches[1] } }
    $nFov.Value = [Math]::Max(0, [Math]::Min(60, $fovExtra))
    $cFovCut.Checked = [bool]($fovLines -match '^\s*cutscenes')
    $cLoot.Checked = Test-Path (RH $g 'loot_anything.txt')
    $cItems.Checked = Test-Path (RH $g 'items_anything.txt')
    $cPlaced.Checked = Test-Path (RH $g 'placed_anything.txt')
    $cWeapons.Checked = Test-Path (RH $g 'weapons_random.txt')
    if ($cWeapons.Checked) {
        $cbRange.SelectedItem = 'Vanilla'
        foreach ($l in @(Get-Content (RH $g 'weapons_random.txt'))) {
            if ($l -match '^\s*elemental\s+(\d+)') { $nElem.Value = [Math]::Min(100, [int]$Matches[1]) }
            if ($l -match '^\s*range\s+(\w+)') { $cbRange.SelectedItem = (Get-Culture).TextInfo.ToTitleCase($Matches[1].ToLower()) }
        }
    }
    $cShops.Checked = Test-Path (RH $g 'shops_anything.txt')
    $cEnc.Checked = Test-Path (RH $g 'encounters.txt')
    $cRewards.Checked = Test-Path (RH $g 'rewards_anything.txt')
    $cRolls.Checked = Test-Path (RH $g 'random_rolls.txt')
    Update-Swatches
    Sync-Controls
}
foreach ($c in $cSpawns, $cNight, $cVirals, $cFol, $cAI, $cUiIcons, $cCrowds, $cUiRainbow) { $c.Add_CheckedChanged({ Sync-Controls }) }
# custom colours and rainbow: one at a time
$cUiRainbow.Add_CheckedChanged({ if ($cUiRainbow.Checked) { $cUiCustom.Checked = $false } })
$uiRandom.Add_SelectedIndexChanged({ Sync-Controls })
$cCrowds.Add_CheckedChanged({ if (-not $cCrowds.Checked) { $cCrowdSpecials.Checked = $false } })
$cUiCustom.Add_CheckedChanged({ if ($cUiCustom.Checked) { $cUiRainbow.Checked = $false }; if (-not $script:loading -and $cUiCustom.Checked -and -not $script:uiCustom.Count) { $bUiPick.PerformClick(); if (-not $script:uiCustom.Count) { $cUiCustom.Checked = $false } } })

# Apply ------------------------------------------------------------------------------------------------
function Remove-IfThere([string]$p, [string]$what) { if (Test-Path $p) { Remove-Item $p -Recurse -Force; Say "  removed $what" } }
function Set-Flag([string]$g, [string]$name, [bool]$on) {
    $p = RH $g $name
    if ($on -and -not (Test-Path $p)) { Set-Content $p 'on' -Encoding ascii; Say "  $name on" }
    elseif (-not $on -and (Test-Path $p)) { Remove-Item $p -Force; Say "  $name off" }
}
function Invoke-Tool([string]$script, [string[]]$argv) {
    $lines = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tools $script) @argv 2>&1
    foreach ($l in $lines) { Say "    $l" }
    $LASTEXITCODE -eq 0
}
function Save-MenuSettings([string]$g) {
    $keep = [ordered]@{ Game = $g; UiCustom = $script:uiCustom }
    try { $keep | ConvertTo-Json | Set-Content $settings -Encoding utf8 } catch {}
}
# Runs the 2.0 builder; true if it worked.
function Invoke-R2Build([string[]]$argv) {
    $dir = Get-R2Dir
    $lines = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $dir 'build.ps1') @argv 2>&1
    $worked = $LASTEXITCODE -eq 0
    foreach ($l in @($lines | Select-Object -Last 12)) { Say "    $l" }
    if ($dir -eq $bundledR2) { Remove-Item (Join-Path $dir 'Data3.pak') -Force -ErrorAction SilentlyContinue }   # the builder's working copy
    if (-not $worked) { Say '  the 2.0 build reported a problem (see above); Data3.pak may be unchanged.' }
    $worked
}
function Get-ArgList($pairs) { foreach ($p in $pairs) { "-$($p[0])"; if ($null -ne $p[1]) { "$($p[1])" } } }
# Makes the 2.0 files when 2.0 isn't installed, or re-runs its build with the installed settings, only the Enemies tab /
# random UI options changed.
function Invoke-R2Rebuild([string]$g) {
    if (-not $script:en) { return }
    $new = Get-NewR2Args
    if ($script:standalone) {
        if (-not $cHook.Checked) { return }   # only removing the Script Hook
        if (-not (Test-WantsR2)) { Set-Content (RH $g 'r2_off.txt') 'on' -Encoding ascii; return }
        Say '  making the 2.0 randomiser files (up to about a minute)...'
        if (Invoke-R2Build (@('-Game', $g) + $FirstFixed + @(Get-ArgList $new))) {
            Set-OurR2 $g
            Remove-Item (RH $g 'r2_off.txt') -Force -ErrorAction SilentlyContinue
        }
        return
    }
    if (-not $script:installed2) { return }
    $old = @($script:installed2 | Where-Object { $Managed -contains $_[0] })
    if ((Format-Args $new) -eq (Format-Args $old)) { return }
    $ours = Test-OurR2 $g
    if ($ours -and -not (Test-WantsR2)) {
        Say '  removing the 2.0 files this menu made (nothing from 2.0 is ticked)...'
        if (Invoke-R2Build @('-Game', $g, '-Uninstall')) { Remove-Item (RH $g 'r2_made_here.txt') -Force; Set-Content (RH $g 'r2_off.txt') 'on' -Encoding ascii }
        return
    }
    $argv = @('-Game', $g) + @(Get-ArgList @($script:installed2 | Where-Object { $Managed -notcontains $_[0] })) + @(Get-ArgList $new)
    $seed = Get-Arg $script:installed2 'Seed'; if ($seed) { $argv += '-Seed', "$($seed[1])" }
    Say '  re-installing the 2.0 randomiser with the new enemy / UI settings (same seed)...'
    if ((Invoke-R2Build $argv) -and $ours) { Set-OurR2 $g }
}
function Invoke-Apply {
    $g = $gameBox.Text.Trim()
    if (Get-Process DyingLightGame -ErrorAction SilentlyContinue) { [void][Windows.Forms.MessageBox]::Show('Close Dying Light first.', 'Script Hook Randomiser'); return }
    $form.UseWaitCursor = $true; $apply.Enabled = $false
    try {
        $out.Clear(); Say "Applying to $g"
        $rh = Join-Path $g 'RandomiserHook'
        $h = Get-HookState $g
        # the hook itself
        if ($cHook.Checked) {
            if (-not (Test-Path $dll)) { Say '  bin\winmm.dll is missing: unzip the whole download again (an antivirus may have removed it).' }
            elseif ($h.Other) { Say '  left the other winmm.dll alone.' }
            elseif (-not $h.Same) { Copy-Item $dll (Join-Path $g 'winmm.dll') -Force; Say "  installed winmm.dll $((Get-Item $dll).VersionInfo.ProductVersion)" }
        } elseif ($h.Installed) { Remove-Item (Join-Path $g 'winmm.dll') -Force; Say '  removed winmm.dll (the Script Hook)' }
        New-Item -ItemType Directory -Force $rh | Out-Null

        # the 2.0 randomiser first: the map fix and crowd list are built from what it installed
        Invoke-R2Rebuild $g

        # DLC map fix (rebuilt every time: it depends on what 2.0 installed)
        Remove-IfThere (RH $g 'dlc_map_fix.pak') 'old dlc_map_fix.pak'
        if ($cMapFix.Checked) { Say '  building the DLC map fix...'; [void](Invoke-Tool 'make_dlc_map_fix.ps1' @('-Game', $g, '-Out', (RH $g 'dlc_map_fix.pak'))) }
        # dialogue (one mode at a time)
        # dialogue: rolled in game every time a line plays (0.24); the old Apply-time pak and its mode file go
        Remove-IfThere (RH $g 'dialogue_shuffle.pak') 'old dialogue_shuffle.pak (dialogue is now rolled in game)'
        Remove-IfThere (RH $g 'dialogue_mode.txt') 'old dialogue_mode.txt'
        if ($rDlgAny.Checked -or $rDlgSame.Checked) {
            $dm = if ($rDlgSame.Checked) { 'same' } else { 'everyone' }
            [void](Invoke-Tool 'make_dialogue_lines.ps1' @('-Game', $g, '-Out', (RH $g 'dialogue_lines.txt')))
            # share the base and interior voice banks between all Harran maps (Early\voice_banks.pak), then tell the hook
            $vbArgs = @('-Game', $g, '-Out', (RH $g 'Early\voice_banks.pak')); if ($cDlgDlc.Checked) { $vbArgs += '-DlcVoices' }
            $shared = Invoke-Tool 'make_voice_banks.ps1' $vbArgs
            $dlcOn = $cDlgDlc.Checked -and $shared
            Set-Content (RH $g 'dialogue_live.txt') (@($dm) + $(if ($shared) { @('shared') } else { @() }) + $(if ($dlcOn) { @('dlc') } else { @() })) -Encoding ascii; Say "  dialogue rolled in game ($dm$(if ($dlcOn) { ', DLC voices in Harran' }))"
        } else { Remove-IfThere (RH $g 'dialogue_live.txt') 'dialogue_live.txt'; Remove-IfThere (RH $g 'dialogue_lines.txt') 'dialogue_lines.txt'; Remove-IfThere (RH $g 'Early\voice_banks.pak') 'voice_banks.pak' }
        # custom UI colours (not with the 2.0 random colours)
        Remove-IfThere (RH $g 'ui_colours.pak') 'old ui_colours.pak (now in RandomiserHook\Early)'
        $uiPak = RH $g 'Early\ui_colours.pak'
        if (Test-Path $uiPak) { Remove-Item $uiPak -Force }
        $cUiAnim.Checked = $false   # on hold: Apply always rebuilds the colour pak without the main menu layer
        $uiAnim = @()
        if ($cUiRainbow.Checked -and $cUiRainbow.Enabled) {
            Say '  building rainbow UI colours...'
            $ra = @('-Game', $g, '-Out', $uiPak, '-Rainbow') + $uiAnim; if ($cUiIcons.Checked) { $ra += '-Icons' }
            [void](Invoke-Tool 'make_ui_colours.ps1' $ra)
        } elseif ($cUiCustom.Checked -and $cUiCustom.Enabled -and $script:uiCustom.Count) {
            Say '  building custom UI colours...'
            [void](Invoke-Tool 'make_ui_colours.ps1' (@('-Game', $g, '-Out', $uiPak, '-Colours', (@($script:uiCustom.Keys | ForEach-Object { "$_=$($script:uiCustom[$_])" }) -join ';')) + $uiAnim))
        } elseif ($cUiAnim.Checked) {
            Say '  building the animated main menu...'
            [void](Invoke-Tool 'make_ui_colours.ps1' @('-Game', $g, '-Out', $uiPak, '-AnimatedMenu'))
        }
        # text the game code colours while it runs (inventory names and stats): ui_text.txt for the hook
        $uiText = RH $g 'ui_text.txt'
        $uiTextLine = if ($cUiRainbow.Checked -and $cUiRainbow.Enabled) { 'rainbow' } elseif ($cUiCustom.Checked -and $cUiCustom.Enabled -and $script:uiCustom.Contains('text')) { "text $($script:uiCustom['text'])" } else { '' }
        if ($uiTextLine) { Set-Content $uiText $uiTextLine -Encoding ascii } else { Remove-IfThere $uiText 'ui_text.txt' }
        # items the random item pools must never give (no display name, or hidden): rebuilt while any item option is on
        $unnamed = RH $g 'items_unnamed.txt'
        if ($cItems.Checked -or $cPlaced.Checked -or $cShops.Checked -or $cRewards.Checked -or $cWeapons.Checked) { Say '  listing items without a name...'; [void](Invoke-Tool 'make_item_names.ps1' @('-Game', $g, '-Out', $unnamed)) }
        else { Remove-IfThere $unnamed 'items_unnamed.txt' }
        # crowd list
        $crowdFile = RH $g 'crowds.txt'
        if (Test-Path $crowdFile) { Remove-Item $crowdFile -Force }
        if ($cCrowds.Checked) { Say '  building the crowd list...'; $ca = @('-Game', $g, '-Out', $crowdFile); if ($cCrowdSpecials.Checked) { $ca += '-Specials' }; [void](Invoke-Tool 'make_crowds.ps1' $ca) }

        # the human ghost + military viral option was removed from the menu: clear what an older version installed
        Remove-IfThere (RH $g 'ghost_fix.pak') 'old ghost_fix.pak'
        Remove-IfThere (RH $g 'ghost_test.pak') 'old ghost_test.pak'
        Remove-IfThere (RH $g 'Data\rnd_wasteland_final_PC.rpack') 'the old ghost fix archive copy (414 MB)'

        Set-Flag $g 'quick_exit.txt' $cQuick.Checked
        Set-Flag $g 'instant_loading.txt' $cInstant.Checked
        if ($cDkms.Enabled) { Set-Flag $g 'mod_settings_off.txt' (-not $cDkms.Checked) }   # greyed out (mod not installed): leave the choice alone
        # field of view (fov.txt: extra N / cutscenes / trace)
        $fovFile = RH $g 'fov.txt'
        $fovNew = @(); if ($nFov.Value -gt 0) { $fovNew += "extra $([int]$nFov.Value)"; if ($cFovCut.Checked) { $fovNew += 'cutscenes' } }
        $fovOld = if (Test-Path $fovFile) { (@(Get-Content $fovFile) -join '|') } else { '' }
        if (-not $fovNew.Count) { Remove-IfThere $fovFile 'fov.txt (field of view)' }
        elseif (($fovNew -join '|') -ne $fovOld) { Set-Content $fovFile $fovNew -Encoding ascii; Say "  field of view: $($fovNew -join ', ')" }
        Set-Flag $g 'loot_anything.txt' $cLoot.Checked
        Set-Flag $g 'items_anything.txt' $cItems.Checked
        Set-Flag $g 'placed_anything.txt' $cPlaced.Checked
        # random weapon stats (weapons_random.txt: elemental N) and the mod blueprints it can use
        $wFile = RH $g 'weapons_random.txt'
        if ($cWeapons.Checked) {
            $wRange = "$($cbRange.SelectedItem)"
            $wLines = @("elemental $([int]$nElem.Value)", "range $($wRange.ToLower())")
            if (-not (Test-Path $wFile) -or ((@(Get-Content $wFile)) -join '|') -ne ($wLines -join '|')) { Set-Content $wFile $wLines -Encoding ascii; Say "  random weapon stats on ($wRange, $([int]$nElem.Value)% elemental)" }
            [void](Invoke-Tool 'make_weapon_mods.ps1' @('-Game', $g, '-Out', (RH $g 'weapon_mods.txt')))
            [void](Invoke-Tool 'make_weapon_repairs.ps1' @('-Game', $g, '-Out', (RH $g 'weapon_repairs.txt')))
            # 0.20: stats past the game's limits are rolled in game, per weapon; the old Apply-time pak is removed
            Remove-IfThere (RH $g 'weapon_stats.pak') 'old weapon_stats.pak (stats are now rolled in game)'
        } else { Remove-IfThere $wFile 'weapons_random.txt'; Remove-IfThere (RH $g 'weapon_mods.txt') 'weapon_mods.txt'; Remove-IfThere (RH $g 'weapon_repairs.txt') 'weapon_repairs.txt'; Remove-IfThere (RH $g 'weapon_stats.pak') 'weapon_stats.pak' }
        Set-Flag $g 'shops_anything.txt' $cShops.Checked
        Set-Flag $g 'encounters.txt' $cEnc.Checked
        # 0.25.1: random safe zone zombies (the Biter-body zombie list from make_crowds.ps1); 0.25.0's safezones.txt goes
        Remove-IfThere (RH $g 'safezones.txt') 'old safezones.txt (safe zones no longer fail)'
        $szFile = RH $g 'safezone_zombies.txt'
        if ($cSafe.Checked) { Say '  building the lying zombie list...'; [void](Invoke-Tool 'make_crowds.ps1' @('-Game', $g, '-Out', $szFile)) } else { Remove-IfThere $szFile 'safezone_zombies.txt' }
        # random XP (xp_random.txt: min / max multiplier)
        $xpFile = RH $g 'xp_random.txt'
        if ($cXp.Checked) {
            $xpName = @($xpRanges.Keys)[$cbXp.SelectedIndex]; $xpR = $xpRanges[$xpName]
            $xpLines = @("min $($xpR[0])", "max $($xpR[1])")
            if (-not (Test-Path $xpFile) -or ((@(Get-Content $xpFile)) -join '|') -ne ($xpLines -join '|')) { Set-Content $xpFile $xpLines -Encoding ascii; Say "  random XP on ($($xpName): $($xpR[2]))" }
        } else { Remove-IfThere $xpFile 'xp_random.txt (random XP)' }
        Set-Flag $g 'rewards_anything.txt' $cRewards.Checked
        Set-Flag $g 'random_rolls.txt' $cRolls.Checked

        Say 'Done.'
        Save-MenuSettings $g
    } catch { Say "ERROR: $($_.Exception.Message)" }
    finally { $form.UseWaitCursor = $false; Update-State }
}

# Uninstall: everything the Script Hook put in the game folder, to the Recycle Bin. $answer ('Yes' = also the logs,
# 'No' = keep the logs, 'Cancel') skips the question (used by the menu test).
function Invoke-Uninstall([string]$answer = '') {
    $g = $gameBox.Text.Trim()
    if (-not (Test-Game $g)) { [void][Windows.Forms.MessageBox]::Show('Pick the Dying Light folder first.', 'Script Hook Randomiser'); return }
    if (Get-Process DyingLightGame -ErrorAction SilentlyContinue) { [void][Windows.Forms.MessageBox]::Show('Close Dying Light first.', 'Script Hook Randomiser'); return }
    $h = Get-HookState $g
    $rh = Join-Path $g 'RandomiserHook'
    $logFiles = @(Get-ChildItem $g -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -eq 'randomiser_hook.log' -or $_.Name -like 'randomiser_crash_*.log' -or $_.Name -eq 'randomiser_items.txt' -or $_.Name -eq 'randomiser_spawn_trace.log' })
    if (-not $h.Installed -and -not (Test-Path $rh) -and -not $logFiles.Count) { $out.Clear(); Say 'The Script Hook is not installed in this game folder: nothing to remove.'; return }
    $ours = Test-OurR2 $g
    if (-not $answer) {
        $what = @()
        if ($ours) { $what += '  - the 2.0 files this menu made (DW\Data3.pak goes back to the game''s original)' }
        if ($h.Installed) { $what += "  - winmm.dll (the Script Hook $($h.Version))" }
        if (Test-Path $rh) { $what += '  - the RandomiserHook folder (every Script Hook option)' }
        $msg = "Uninstall the Script Hook from`n$g ?`n`nThis removes:`n" + ($what -join "`n") + "`n`nThe Script Hook's files go to the Recycle Bin." + $(if (-not $ours -and $script:installed2) { ' The 2.0 randomiser is not touched (uninstall it from its own menu).' }) +
               $(if ($logFiles.Count) { "`n`nAlso remove its $($logFiles.Count) log and crash report files?`n  Yes: remove them too`n  No: keep them`n  Cancel: don't uninstall" } else { "`n`nPress Yes to uninstall." })
        $buttons = if ($logFiles.Count) { 'YesNoCancel' } else { 'YesNo' }
        $answer = "$([Windows.Forms.MessageBox]::Show($msg, 'Uninstall the Script Hook', $buttons, 'Question'))"
        if (-not $logFiles.Count -and $answer -eq 'No') { $answer = 'Cancel' }
    }
    if ($answer -eq 'Cancel') { return }
    Add-Type -AssemblyName Microsoft.VisualBasic
    $recycle = [Microsoft.VisualBasic.FileIO.RecycleOption]::SendToRecycleBin; $uiOpt = [Microsoft.VisualBasic.FileIO.UIOption]::OnlyErrorDialogs
    $form.UseWaitCursor = $true
    try {
        $out.Clear(); Say "Uninstalling the Script Hook from $g"
        if ($h.Other) { Say '  left the other winmm.dll alone (it belongs to another mod).' }
        if ($h.Installed) { [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteFile((Join-Path $g 'winmm.dll'), $uiOpt, $recycle); Say '  removed winmm.dll (to the Recycle Bin)' }
        if ($ours) { Say '  putting the game''s original Data3.pak back...'; if (-not (Invoke-R2Build @('-Game', $g, '-Uninstall'))) { Say '  stopped: the 2.0 files could not be removed, so the RandomiserHook folder was kept.'; return } }
        if (Test-Path $rh) { [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteDirectory($rh, $uiOpt, $recycle); Say '  removed the RandomiserHook folder (to the Recycle Bin)' }
        if ($answer -eq 'Yes' -and $logFiles.Count) { foreach ($l in $logFiles) { [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteFile($l.FullName, $uiOpt, $recycle) }; Say "  removed $($logFiles.Count) log and crash report files (to the Recycle Bin)" }
        elseif ($logFiles.Count) { Say "  kept $($logFiles.Count) log and crash report files" }
        Say 'Done. The game now runs without the Script Hook. To put it back, tick "Install the Script Hook" and press Apply.'
    } catch { Say "ERROR: $($_.Exception.Message)" }
    finally { $form.UseWaitCursor = $false; Update-State }
}

# Export: a zip with the installed DW\Data3.pak and a note for a friend (co-op needs the same file on both PCs).
# $file skips the save window and the message boxes (used by the menu test).
function Invoke-Export([string]$file = '') {
    $quiet = [bool]$file
    $g = $gameBox.Text.Trim(); $pak = Join-Path $g 'DW\Data3.pak'
    $tell = { param($t) $out.Clear(); Say $t; if (-not $quiet) { [void][Windows.Forms.MessageBox]::Show($t, 'Export') } }
    if (-not (Test-Game $g)) { & $tell 'Pick the Dying Light folder first.'; return }
    $set2 = Read-Installed2 $g
    if (-not $set2) { & $tell 'There is nothing to export yet: DW\Data3.pak has no randomiser files in it. Tick what you want on the Enemies tab, press Apply, then export.'; return }
    # other game paks 2.0 changed (Hellraid in The Following, subtitles, Following dialogue) are the game's own files: never put in the zip
    $others = @(Get-ChildItem (Join-Path $g 'DW*') -Recurse -Filter '*.randomiser-backup' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name -replace '\.randomiser-backup$', '' })
    if ($others.Count) {
        $why = "These options also changed game files that can't be shared: $($others -join ', '). Your friend's game won't match yours.`n`nTurn them off first ('Hellraid enemies in The Following too' in the spawn pool window, or subtitles / dialogue in the 2.0 menu) and press Apply."
        & $tell $why; return
    }
    if (-not $file) {
        $d = New-Object Windows.Forms.SaveFileDialog -Property @{ Title = 'Export for a friend'; Filter = 'Zip file (*.zip)|*.zip'; FileName = 'Dying Light Randomiser - for a friend.zip'; InitialDirectory = [Environment]::GetFolderPath('Desktop') }
        if ($d.ShowDialog() -ne 'OK') { return }
        $file = $d.FileName
    }
    $dlcs = @()
    if (@($set2 | Where-Object { $_[0] -in 'FreaksInHarran', 'MotherInHarran', 'FollowingArchive', 'Mother' -or ($_[0] -eq 'Freaks' -and $_[1] -ne 'None') }).Count) { $dlcs += 'The Following' }
    if (Get-Arg $set2 'Hellraid') { $dlcs += 'Hellraid' }
    $note = @('Dying Light Randomiser: files for playing together (EXPERIMENTAL, not tested with two players yet)', '',
        'Both players need the same DW\Data3.pak, or the game does not let you join each other.', '',
        'What to do:', '1. Close Dying Light.',
        '2. In Steam: right-click Dying Light > Manage > Browse local files. This opens the game folder.',
        '3. If you already use a mod that has its own DW\Data3.pak, make a copy of that file first.',
        '4. Copy the DW folder from this zip into the game folder and choose to replace Data3.pak.',
        '5. Start the game and join your friend.', '',
        'Both of you also need the same game version.')
    if ($dlcs.Count) { $note += "These files use enemies from: $($dlcs -join ' and '). Both of you should own it, or the game may crash." }
    $note += '', 'If either of you changes the randomiser settings afterwards, the files no longer match: export and send them again.', '',
        'To go back to the normal game: in Steam, right-click Dying Light > Properties > Installed Files > Verify integrity of game files.'
    $tmp = "$file.tmp"
    try {
        Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
        $z = [IO.Compression.ZipFile]::Open($tmp, 'Create')
        try {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, $pak, 'DW/Data3.pak')
            $w = New-Object IO.StreamWriter($z.CreateEntry('READ ME FIRST.txt').Open()); $w.Write($note -join "`r`n"); $w.Dispose()
        } finally { $z.Dispose() }
        Move-Item -LiteralPath $tmp -Destination $file -Force
        $out.Clear(); Say "Exported to $file"
        Say 'Send that zip to your friend; the steps are in its READ ME FIRST.txt.'
        Say 'Experimental: not tested with two players yet. If you press Apply with other spawn or random colour settings later, export again.'
        if (-not $quiet) { Start-Process explorer.exe "/select,`"$file`"" }
    } catch { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue; & $tell "The export failed: $($_.Exception.Message)" }
}
$browse.Add_Click({
    $d = New-Object Windows.Forms.FolderBrowserDialog -Property @{ Description = 'Pick the Dying Light folder (the one with DyingLightGame.exe)' }
    if ($d.ShowDialog() -eq 'OK') { $gameBox.Text = $d.SelectedPath; Update-State }
})
# only reload when a folder really changed: reloading reads the ticks back from the game folder (drops unsaved changes)
$gameBox.Add_Leave({ if ($gameBox.Text.Trim() -ne $script:loadedGame) { Update-State } })
$apply.Add_Click({ Invoke-Apply })
$uninst.Add_Click({ Invoke-Uninstall })
$logs.Add_Click({ Start-Process explorer.exe $gameBox.Text.Trim() })
$help.Add_Click({ $f = Join-Path $here 'README.txt'; if (-not (Test-Path $f)) { $f = Join-Path $here 'INSTALL.md' }; if (Test-Path $f) { Start-Process notepad.exe "`"$f`"" } })
$export.Add_Click({ Invoke-Export })

Update-State
if (-not (Test-Path $dll)) { Say 'bin\winmm.dll is missing: unzip the whole download again (an antivirus may have removed it).' }
Say 'Ticks show what is in the game folder now. Change them and press Apply.'
Say 'After an install from the 2.0 menu, press Apply here again so the map fixes match it.'
$cUiAnim.Visible = $false   # on hold (see above)
if ($env:HOOK_MENU_TEST) { $form.Add_Shown({ & ([scriptblock]::Create($env:HOOK_MENU_TEST)) }) }
[void]$form.ShowDialog()