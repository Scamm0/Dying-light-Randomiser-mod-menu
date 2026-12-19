# Writes RandomiserHook\items_unnamed.txt: items the hook's random pools (any item, placed items, shops, rewards) must
# never give, because the player couldn't see or handle them.
#
# Why (user, 25 Nov): some random loot had a blank name and, once picked up, sat in the inventory's lower weapon slots
# for good, taking backpack space. Those were item types the game only uses internally: zombie head props (BucketHat,
# Mashroom), finisher and ground-pound "items", enemy-only weapons, bullet and effect items, bundles. They have no
# display name and are often marked Visibility(false).
#
# An item counts as named when its display-name key has English text. The key is the item's own Name("&Key&") line
# when it has one (ZZZZ_Bow uses Melee_Bow_N), otherwise "<item>_N" (Melee_WrenchAGen_N = "Pipe Wrench"). Keys are
# matched without regard to case. Listed: every item with no such text, and every item with Visibility(false).
# Reads the game's paks (originals when the 2.0 mod keeps a .randomiser-backup); writes only -Out.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\items_unnamed.txt')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
function Get-Original([string]$pak) { if (Test-Path "$pak.randomiser-backup") { "$pak.randomiser-backup" } else { $pak } }

# 1. English text keys: base language pak, DLC language paks and loose DLC text files
$keys = New-Object 'Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
function Add-TextKeys([byte[]]$b) {
    if ($b.Length -lt 8) { return }
    $n = [BitConverter]::ToUInt32($b, 4); $o = 8
    for ($i = 0; $i -lt $n -and $o + 2 -le $b.Length; $i++) {
        $kl = [BitConverter]::ToUInt16($b, $o); $o += 2; $k = [Text.Encoding]::ASCII.GetString($b, $o, $kl); $o += $kl
        $tl = [BitConverter]::ToUInt16($b, $o); $o += 2
        if ($tl -gt 0 -and [Text.Encoding]::Unicode.GetString($b, $o, $tl * 2).Trim()) { [void]$keys.Add($k) }
        $o += $tl * 2
    }
}
function Read-Bins([string]$pak) {
    $z = [IO.Compression.ZipFile]::OpenRead((Get-Original $pak))
    try { foreach ($e in @($z.Entries | Where-Object { $_.Name -like '*texts_all.bin' })) { $s = $e.Open(); $ms = New-Object IO.MemoryStream; $s.CopyTo($ms); $s.Dispose(); Add-TextKeys $ms.ToArray() } } finally { $z.Dispose() }
}
$enPak = Join-Path $Game 'DW\DataEn.pak'
if (-not (Test-Path $enPak)) { "No DW\DataEn.pak (English text); can't tell which items have names. Not written."; exit 2 }
Read-Bins $enPak
foreach ($p in @(Get-ChildItem $Game -Recurse -Filter '*En*.pak' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '\\DW_DLC' })) { Read-Bins $p.FullName }
foreach ($f in @(Get-ChildItem $Game -Recurse -Filter '*texts_all.bin' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '\\DW_DLC' -and $_.FullName -match '(?i)\\DataEn\\' })) { Add-TextKeys ([IO.File]::ReadAllBytes($f.FullName)) }

# 2. Item definitions (later paks win, like the game)
$paks = @(Get-ChildItem (Join-Path $Game 'DW') -Filter 'Data*.pak' | Where-Object { $_.Name -match '^Data\d+\.pak$' } | Sort-Object Name | ForEach-Object FullName)
$paks += @(Get-ChildItem $Game -Directory -Filter 'DW_DLC*' | ForEach-Object { Get-ChildItem $_.FullName -Filter '*.pak' | Sort-Object Name | ForEach-Object FullName })
$items = @{}
foreach ($p in $paks) {
    $z = [IO.Compression.ZipFile]::OpenRead((Get-Original $p))
    try {
        foreach ($e in @($z.Entries | Where-Object { $_.FullName -match '^data/scripts/inventory/.*\.scr$' })) {
            $rd = New-Object IO.StreamReader($e.Open()); $t = $rd.ReadToEnd(); $rd.Dispose()
            foreach ($m in [regex]::Matches($t, '(?s)\bItem\("([^"]+)",\s*\w+\)\s*\{(.*?)\n    \}')) {
                # an item can be defined more than once (ZZZZ_Bow twice, once without its Name line): named if ANY
                # definition gives it a name with text; hidden only if EVERY definition hides it
                $b = $m.Groups[2].Value; $n = $m.Groups[1].Value
                if (-not $items.ContainsKey($n)) { $items[$n] = @{ Keys = @("${n}_N"); Hidden = $true } }
                if ($b -match 'Name\("&([^&"]+)&"\)') { $items[$n].Keys += $Matches[1] }
                if ($b -notmatch 'Visibility\(\s*false\s*\)') { $items[$n].Hidden = $false }
            }
        }
    } finally { $z.Dispose() }
}
if ($items.Count -lt 100 -or $keys.Count -lt 1000) { "Only $($items.Count) items and $($keys.Count) text keys found; not written."; exit 3 }

# money items are hidden but only add cash when picked up: kept
$list = @(foreach ($n in $items.Keys) { $i = $items[$n]; if ($n -like 'Cash_*') { continue }; if ($i.Hidden -or -not @($i.Keys | Where-Object { $keys.Contains($_) }).Count) { $n } }) | Sort-Object
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$head = @('# Written by tools\make_item_names.ps1 (Script Hook Menu Apply). Items with no English name or Visibility(false):',
          '# the hook''s random item pools never give these. One item name per line.')
[IO.File]::WriteAllLines($Out, [string[]]($head + $list))
"Items without a name or hidden: $($list.Count) of $($items.Count) item definitions ($($keys.Count) English text keys). Wrote $(Split-Path $Out -Leaf)"
