# Writes RandomiserHook\weapon_mods.txt: the weapon mod blueprints the hook may put on a freshly made weapon
# ("Random weapon stats", 0.19: some weapons come with a random elemental effect).
#
# A weapon mod blueprint is a Craftplan item (data/scripts/inventory/collectables*.scr, base game and DLC) with
# CraftplanType "Weapon", "WeaponDLC" or "Weapon10in12", an Elemental(...) line (poison, bleeding, shock, burning,
# impact, freeze...) and no CraftedItem (blueprints that make a new item, like the Molotov, are left out).
# The hook applies one with the game's own Crafting::Workshop::FakeCraft, which checks that it suits the weapon.
# Reads the game's paks (originals when the 2.0 mod keeps a .randomiser-backup); writes only -Out.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\weapon_mods.txt')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
function Get-Original([string]$pak) { if (Test-Path "$pak.randomiser-backup") { "$pak.randomiser-backup" } else { $pak } }
$paks = @(Get-ChildItem (Join-Path $Game 'DW') -Filter 'Data*.pak' | Where-Object { $_.Name -match '^Data\d+\.pak$' } | Sort-Object Name | ForEach-Object FullName)
$paks += @(Get-ChildItem $Game -Directory -Filter 'DW_DLC*' | ForEach-Object { Get-ChildItem $_.FullName -Filter '*.pak' | Sort-Object Name | ForEach-Object FullName })
$mods = [ordered]@{}
foreach ($p in $paks) {
    $z = [IO.Compression.ZipFile]::OpenRead((Get-Original $p))
    try {
        foreach ($e in @($z.Entries | Where-Object { $_.FullName -match '^data/scripts/inventory/collectables.*\.scr$' })) {
            $rd = New-Object IO.StreamReader($e.Open()); $t = $rd.ReadToEnd(); $rd.Dispose()
            foreach ($m in [regex]::Matches($t, '(?s)\bItem\("(Craftplan[^"]*)",\s*\w+\)\s*\{(.*?)\n    \}')) {
                $b = $m.Groups[2].Value
                $type = [regex]::Match($b, 'CraftplanType\("([^"]*)"').Groups[1].Value
                $el = [regex]::Match($b, 'Elemental\((\w+)')
                if ($type -match '^Weapon' -and $el.Success -and $b -notmatch 'CraftedItem\(') { $mods[$m.Groups[1].Value] = $el.Groups[1].Value }
            }
        }
    } finally { $z.Dispose() }
}
if ($mods.Count -lt 5) { "Only $($mods.Count) weapon mod blueprints found; not written."; exit 2 }
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$lines = @('# Written by tools\make_weapon_mods.ps1 (Script Hook Menu Apply): weapon mod blueprints with an elemental effect.',
           '# blueprint name, then its elemental (for reference). The hook picks one at random.') + @($mods.Keys | ForEach-Object { "$_ $($mods[$_])" })
[IO.File]::WriteAllLines($Out, [string[]]$lines)
"Weapon mod blueprints: $($mods.Count) ($((@($mods.Values) | Group-Object | ForEach-Object { "$($_.Count) $($_.Name -replace 'Elemental_', '')" }) -join ', ')). Wrote $(Split-Path $Out -Leaf)"
