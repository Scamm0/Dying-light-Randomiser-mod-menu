# Writes RandomiserHook\dialogue_lines.txt: every voice the game has recorded, with the voice group it belongs to and
# its speaker, for the hook's in-game dialogue randomiser (rolled every time a line plays).
#
# 0.24.9: the names come from the voice banks themselves (the name table at the start of each SpeechEn\Data\*.csb).
# 0.24.5 read the .spb files, which turned out to be the lip-sync index: the Bozak Horde's and Hellraid's are empty,
# but their .csb banks hold 134 and 234 voiced lines (lines without lip-sync data; mouths don't move).
# 0.24.5: the list comes from the voice banks' index files (DW\SpeechEn\Data\*.spb and each DLC's SpeechEn), not from
# the dialogue files. 0.24.4's list (from data/dialogs) had 608 lines with no recorded voice (every DLC16, DLC24 and
# DLC49 line, and 188 base ones); asking the engine for one of those seems to stall speech and sound for about a minute.
# The banks also hold the lines spoken outside conversations (encounter and nearby-NPC chatter, "Enc..."/"Chatter..."),
# which the dialogue files don't list.
#
# Groups (which banks each map loads, from data/scripts/audio/audiodata.scr):
#   base      all_quests_local, common_local_1, common_local_2: every Harran map (AudioProc "map_default")
#   int       slums_interior_quests_local: the one map "slums_interior" (shared with Harran by Early\voice_banks.pak)
#   DW_DLCnn  that DLC's own bank (The Following, the Bozak Horde, Hellraid; Cuisine & Cargo has none)
# Left out: the player's effort sounds (playerm1_..., grunts and breathing, not speech).
# Speaker (for "Same speaker"): the id's first word (Jade_...), or for chatter (Enc.../Chatter...) the last word that
# names a person (cutscene lines cin_... too) (EncEscortB_01CHT01_Omar -> omar, ChatterMeleeFighterL_04_MaskedBandit01 -> maskedbandit01).
# Ids keep the dialogue files' capitals where they're known (the banks store them in lower case).
# Reads the voice banks' name tables, Data0 and the DLC paks' dialogue files; writes only -Out.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\dialogue_lines.txt')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$latin1 = [Text.Encoding]::GetEncoding(28591)
function Get-Original([string]$pak) { if (Test-Path "$pak.randomiser-backup") { "$pak.randomiser-backup" } else { $pak } }

# Capitals from the dialogue files.
$case = @{}
$paks = @(Get-Original (Join-Path $Game 'DW\Data0.pak'))
foreach ($dir in Get-ChildItem $Game -Directory -Filter 'DW_DLC*') {
    foreach ($p in Get-ChildItem $dir.FullName -Filter '*.pak' | Sort-Object Name) { $paks += Get-Original $p.FullName }
}
foreach ($p in $paks) {
    $z = [IO.Compression.ZipFile]::OpenRead($p)
    try {
        foreach ($e in $z.Entries) {
            if ($e.FullName -notlike 'data/dialogs/*.xml') { continue }
            $r = New-Object IO.StreamReader($e.Open(), $latin1); $t = $r.ReadToEnd(); $r.Dispose()
            foreach ($m in [regex]::Matches($t, '<line\s(?:[^>]*\s)?id="([^"\s]+)"')) { $case[$m.Groups[1].Value.ToLower()] = $m.Groups[1].Value }
        }
    } finally { $z.Dispose() }
}

# The banks, base first so a line in both keeps its base group.
$banks = New-Object Collections.Generic.List[object]
$base = Join-Path $Game 'DW\SpeechEn\Data'
foreach ($b in 'all_quests_local', 'common_local_1', 'common_local_2') { $banks.Add(@('base', (Join-Path $base "$b.csb"))) }
$banks.Add(@('int', (Join-Path $base 'slums_interior_quests_local.csb')))
foreach ($dir in Get-ChildItem $Game -Directory -Filter 'DW_DLC*' | Sort-Object Name) {
    $sp = Join-Path $dir.FullName 'SpeechEn\Data'
    if (Test-Path $sp) { foreach ($f in Get-ChildItem $sp -Filter '*.csb') { $banks.Add(@($dir.Name, $f.FullName)) } }
}
function Get-Speaker([string]$id) {
    $w = $id.ToLower() -split '_'
    if ($w[0] -notmatch '^(enc|chatter|cin$)') { return $w[0] }
    for ($i = $w.Count - 1; $i -ge 1; --$i) {
        if ($w[$i] -match '^\d+$' -or $w[$i] -match '^\d*(cht|dlg|tlk|onc|usa|nea|end|gre)\d*$') { continue }
        return $w[$i]
    }
    $w[0]
}
$seen = @{}; $lines = New-Object Collections.Generic.List[string]; $missing = 0
foreach ($bk in $banks) {
    if (-not (Test-Path $bk[1])) { ++$missing; continue }
    # the name table is at the start of the bank (all within the first 0x50000 bytes in every bank checked)
    $fs = [IO.File]::OpenRead($bk[1]); $nb = [int][Math]::Min(1MB, $fs.Length); $buf = New-Object byte[] $nb; [void]$fs.Read($buf, 0, $nb); $fs.Dispose()
    $s = $latin1.GetString($buf)
    foreach ($m in [regex]::Matches($s, '(?<![A-Za-z0-9_])[a-z][a-z0-9]*_[a-z0-9_]{2,}(?![A-Za-z0-9_])')) {
        $low = $m.Value
        if ($low.Length -ge 80 -or $seen.ContainsKey($low) -or $low -like 'playerm1_*') { continue }
        $seen[$low] = 1
        $id = if ($case.ContainsKey($low)) { $case[$low] } else { $low }
        $lines.Add("$($bk[0]) $id $(Get-Speaker $id)")
    }
}
if ($lines.Count -lt 100) { "Only $($lines.Count) voices found in the voice banks ($missing bank files missing)."; exit 2 }
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$head = @('# Written by tools\make_dialogue_lines.ps1 (Script Hook Menu Apply): voice group, line id, speaker. One line per recorded voice.')
[IO.File]::WriteAllLines($Out, [string[]]($head + $lines))
$byGroup = ($lines | ForEach-Object { ($_ -split ' ')[0] } | Group-Object | ForEach-Object { "$($_.Count) $($_.Name)" }) -join ', '
"Dialogue lines: $($lines.Count) recorded voices ($byGroup) from $($banks.Count - $missing) voice banks. Wrote $(Split-Path $Out -Leaf)"
