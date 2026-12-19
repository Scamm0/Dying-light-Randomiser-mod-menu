# Writes RandomiserHook\weapon_repairs.txt: every melee weapon's and firearm's AllowedRepairs from the game's files
# ("Random weapon tiers and stats", 0.21: random repair counts, rolled in game).
#
# The hook uses it to check where the game keeps the repair limit before changing anything: AllowedRepairs is parsed
# into a record at +0x180 in the weapon's item type, field +0x20 (gamedll +0x7228F0, called from the weapon parser
# at +0x7417EF), so it should be at type+0x1A0. The hook compares that field with these values for every weapon
# type and only writes new repair limits if (nearly) all of them match.
# Reads only the paks mounted on every map (DataN.pak, DW_DLCnn\DataDLCnn_n.pak); writes only -Out.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\weapon_repairs.txt')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$sources = @(Get-ChildItem (Join-Path $Game 'DW') -Filter 'Data*.pak' | Where-Object { $_.Name -match '^Data\d+\.pak$' } | Sort-Object Name | ForEach-Object FullName)
$sources += @(Get-ChildItem $Game -Directory -Filter 'DW_DLC*' | ForEach-Object { Get-ChildItem $_.FullName -Filter 'DataDLC*.pak' | Where-Object { $_.Name -match '^DataDLC\d+_\d+\.pak$' } | Sort-Object Name | ForEach-Object FullName })
$files = @{}
foreach ($p in $sources) {
    $src = if (Test-Path "$p.randomiser-backup") { "$p.randomiser-backup" } else { $p }
    $z = [IO.Compression.ZipFile]::OpenRead($src)
    try {
        foreach ($e in @($z.Entries | Where-Object { $_.FullName -match '^data/scripts/inventory/inventory[^/]*\.scr$' })) {
            $rd = New-Object IO.StreamReader($e.Open()); $files[$e.FullName] = $rd.ReadToEnd(); $rd.Dispose()
        }
    } finally { $z.Dispose() }
}
$rep = [ordered]@{}
foreach ($t in $files.Values) {
    foreach ($m in [regex]::Matches($t, '(?s)\bItem\("([^"]+)",\s*CategoryType_(Melee|Firearm)\)\s*\{(.*?)\n    \}')) {
        $a = [regex]::Match($m.Groups[3].Value, 'AllowedRepairs\(\s*(\d+)\s*\)')
        if ($a.Success) { $rep[$m.Groups[1].Value] = [int]$a.Groups[1].Value }   # the last definition wins, like the game
    }
}
if ($rep.Count -lt 20) { "Only $($rep.Count) weapons with AllowedRepairs found; not written."; exit 2 }
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$lines = @('# Written by tools\make_weapon_repairs.ps1 (Script Hook Menu Apply): weapon name, AllowedRepairs from the game''s files.') + @($rep.Keys | ForEach-Object { "$_ $($rep[$_])" })
[IO.File]::WriteAllLines($Out, [string[]]$lines)
"Weapon repair limits: $($rep.Count) weapons ($((@($rep.Values) | Group-Object | Sort-Object { [int]$_.Name } | ForEach-Object { "$($_.Count) x$($_.Name)" }) -join ', ')). Wrote $(Split-Path $Out -Leaf)"
