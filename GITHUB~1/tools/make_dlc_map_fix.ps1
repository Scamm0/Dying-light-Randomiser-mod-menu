# Builds dlc_map_fix.pak for the RandomiserHook folder: fixes the crashes on the DLC side maps
# (Prison, Be the Zombie tutorial, Hellraid, Bozak Horde stadium, the challenge maps) and when going
# back to the main menu, when the 2.0 randomiser adds DLC-exclusive enemies (Hellraid, the Mother,
# the military viral) to the spawn lists. Every map must list the same extra archives: moving from a
# map that has them to one that doesn't crashes the game (engine+0xD35EE).
#
# Why: 2.0 makes every Harran map load extra archives (CrossLevelPack lines in the map's .startprop
# file, written to DW\Data3.pak). The DLC side maps' start files are in DLC paks that outrank Data3.pak,
# so they never get those lines: switching to them crashes while loading (engine+0xD35EE), and enemies
# whose model is in a missing archive crash on spawn (gamedll+0x622147, e.g. the Mother in BTZ).
# The Script Hook mounts RandomiserHook above every DLC pak, so a start file there wins.
#
# What it does: reads which extra CrossLevelPack lines 2.0 added to Harran's slums.startprop (Data3.pak
# vs the original in Data2.pak), then copies every DLC side map's own start file with those lines added.
# Reads the game's paks only; writes one pak to -Out. If 2.0 added no extra archives, writes nothing.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\dlc_map_fix.pak')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$latin1 = [Text.Encoding]::GetEncoding(28591)   # start files are plain 8-bit text; keep every byte as it is

function Read-Entry([string]$pak, [string]$name) {
    if (-not (Test-Path $pak)) { return $null }
    $z = [IO.Compression.ZipFile]::OpenRead($pak)
    try {
        $e = $z.GetEntry($name); if (-not $e) { return $null }
        $r = New-Object IO.StreamReader($e.Open(), $latin1); $t = $r.ReadToEnd(); $r.Dispose(); $t
    } finally { $z.Dispose() }
}
function Get-PackLines([string]$text) {
    @(([regex]::Matches($text, '(?m)^[ \t]*CrossLevelPack\("([^"]+)"[^\r\n]*')) | ForEach-Object { $_.Groups[1].Value })
}

# 1. Which archives did 2.0 add to Harran's maps?
$mapFile = 'data/maps/slums/slums.startprop'
$orig = Read-Entry (Join-Path $Game 'DW\Data2.pak') $mapFile
$mod  = Read-Entry (Join-Path $Game 'DW\Data3.pak') $mapFile
if (-not $orig) { throw "Could not read $mapFile from DW\Data2.pak" }
if (-not $mod)  { "The 2.0 mod didn't change Harran's start files (no DLC-exclusive enemies installed): nothing to fix."; return }
$extra = @(Get-PackLines $mod | Where-Object { (Get-PackLines $orig) -notcontains $_ })
if (-not $extra.Count) { "The 2.0 mod adds no extra archives to Harran's maps: nothing to fix."; return }
"Extra archives the 2.0 mod loads on Harran's maps: " + ($extra -join ', ')

# 2. Every DLC map's own start file (the highest-ranked copy among the DLC paks), with those lines added.
#    The Following's maps (DW_DLC17: wasteland, wasteland_final) too: until 22 Nov they were left to 2.0, but with
#    the menu carrying the extra archives, loading The Following from the menu dropped some of them and crashed
#    (engine+0xD35EE, tested 22 Nov: wasteland lacked wasteland_final, wasteland_final lacked all three). A map never
#    lists itself (wasteland already loads its own archive as the level).
$found = @{}
foreach ($dir in Get-ChildItem $Game -Directory -Filter 'DW_DLC*') {
    foreach ($pak in Get-ChildItem $dir.FullName -Filter '*.pak' | Sort-Object Name) {   # later paks in a DLC win
        $z = [IO.Compression.ZipFile]::OpenRead($pak.FullName)
        $names = @($z.Entries | Where-Object { $_.Name -like '*.startprop' } | ForEach-Object FullName)
        $z.Dispose()
        foreach ($n in $names) { $found[$n] = $pak.FullName }
    }
}
# The main menu is a map too (menu_lvl_new). 2.0 leaves its start file alone, and going from a map that
# holds the extra archives back to the menu crashed the same way (engine+0xD35EE, tested 21 Nov). Its start
# file is in the base paks; take the highest-ranked copy (Data3 > Data2 > ...).
foreach ($pak in Get-ChildItem (Join-Path $Game 'DW') -Filter 'Data*.pak' | Where-Object { $_.Name -match '^Data\d+\.pak$' } | Sort-Object Name) {
    $z = [IO.Compression.ZipFile]::OpenRead($pak.FullName)
    if ($z.GetEntry('data/maps/menu_lvl_new/menu_lvl_new.startprop')) { $found['data/maps/menu_lvl_new/menu_lvl_new.startprop'] = $pak.FullName }
    $z.Dispose()
}
$outDir = Split-Path $Out
New-Item -ItemType Directory -Force $outDir | Out-Null
if (Test-Path $Out) { Remove-Item $Out }
$zip = [IO.Compression.ZipFile]::Open($Out, 'Create')
$count = 0
try {
    foreach ($n in ($found.Keys | Sort-Object)) {
        $text = Read-Entry $found[$n] $n
        $have = Get-PackLines $text
        $self = [IO.Path]::GetFileNameWithoutExtension($n)
        # The Following's own archives (wasteland, wasteland_final) can't both load on The Following's maps: adding
        # wasteland_final to wasteland crashed while loading (engine+0xD47D5, anim actions, 22 Nov). So the menu and
        # The Following's maps share only the other extras (hellraid): going between them then drops nothing.
        $followingMap = $n -like 'data/maps/wasteland*' -or $n -like 'data/maps/menu_lvl_new/*'
        $add = @($extra | Where-Object { $have -notcontains $_ -and $_ -ne $self -and -not ($followingMap -and $_ -like 'wasteland*') })
        $m = [regex]::Matches($text, '(?m)^([ \t]*)CrossLevelPack\([^\r\n]*') | Select-Object -Last 1
        if (-not $m) { "  skipped $n (no CrossLevelPack lines to follow)"; continue }
        $nl = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
        $lines = ($add | ForEach-Object { $nl + $m.Groups[1].Value + "CrossLevelPack(`"$_`", `"`")" }) -join ''
        $new = $text.Insert($m.Index + $m.Length, $lines)
        $e = $zip.CreateEntry($n)
        $s = $e.Open(); $b = $latin1.GetBytes($new); $s.Write($b, 0, $b.Length); $s.Dispose()
        "  {0}  (from {1}): added {2}" -f $n, (Split-Path $found[$n] -Leaf), ($(if ($add.Count) { $add -join ', ' } else { 'nothing, already listed' }))
        $count++
        # The menu in two versions (22 Nov): the one above (light: no Following archives) for the game start and after
        # The Following, so The Following can load; and menu_lvl_new_full.startprop with every extra archive, which the
        # hook (0.11.3+) opens instead when the last map played was Harran or a DLC side map. Going from Harran to the
        # light menu crashed (engine+0xD35EE): an archive Harran loaded can't be dropped.
        if ($n -like 'data/maps/menu_lvl_new/*') {
            $addFull = @($extra | Where-Object { $have -notcontains $_ })
            $full = $text.Insert($m.Index + $m.Length, (($addFull | ForEach-Object { $nl + $m.Groups[1].Value + "CrossLevelPack(`"$_`", `"`")" }) -join ''))
            $e2 = $zip.CreateEntry('data/maps/menu_lvl_new/menu_lvl_new_full.startprop')
            $s2 = $e2.Open(); $b2 = $latin1.GetBytes($full); $s2.Write($b2, 0, $b2.Length); $s2.Dispose()
            "  data/maps/menu_lvl_new/menu_lvl_new_full.startprop: menu after Harran, added $($addFull -join ', ')"
        }
    }
} finally { $zip.Dispose() }
"Wrote $count map start files to $Out"
