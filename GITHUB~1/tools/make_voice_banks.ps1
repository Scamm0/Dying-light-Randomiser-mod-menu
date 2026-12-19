# Writes RandomiserHook\Early\voice_banks.pak: data/scripts/audio/audiodata.scr with the base game's voice banks shared
# between all of Harran's maps, so in-game dialogue (0.24.1) can use every base-game line on every Harran map.
#
# audiodata.scr gives each map its banks. Every Harran map calls "map_default" (all_quests_local, common_local_1/2),
# except the one map "slums_interior", which loads only slums_interior_quests_local (5 MB) and common_local_1. So:
#   map_default     + slums_interior_quests_local   (5 MB more per map)
#   slums_interior  + all_quests_local, common_local_2
# DLC banks are not added (all_in_maps_local_dlc17 alone is 309 MB). An earlier try that added them (0.13 notes, 24 Nov)
# changed nothing, but that pak was mounted after the DLC sweep; this one goes in RandomiserHook\Early, mounted right
# after the base game's data, before audiodata.scr is first read.
#
# -DlcVoices (0.24.9, "DLC voices in Harran"): also loads each installed DLC's voice bank
# (DW_DLCnn\SpeechEn\Data\all_in_maps_local_dlcnn.csb: The Following 316 MB, Bozak Horde 44 MB, Hellraid 45 MB) on the
# Harran maps. A new AudioProc "randomiser_dlc_voices" loads them, and every base-game map's AudioProc calls it after
# map_default (map_default itself is left alone: the DLC maps call it too, and they load their own bank already). The
# DLC maps' AudioProcs live in the DLCs' own audiodata_dlcnn.scr and aren't touched. "chromed" isn't touched either (the
# DLC files redefine it).
# Reads Data0.pak and lists the DLC speech folders; writes only -Out.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\Early\voice_banks.pak'),
    [switch]$DlcVoices
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$latin1 = [Text.Encoding]::GetEncoding(28591)
$z = [IO.Compression.ZipFile]::OpenRead((Join-Path $Game 'DW\Data0.pak'))
try { $rd = New-Object IO.StreamReader($z.GetEntry('data/scripts/audio/audiodata.scr').Open(), $latin1); $t = $rd.ReadToEnd(); $rd.Dispose() } finally { $z.Dispose() }
function Add-Lines([string]$text, [string]$proc, [string[]]$add) {
    $m = [regex]::Match($text, '(?s)(AudioProc\("' + [regex]::Escape($proc) + '"\)\s*\{.*?)(\r?\n\s*\})')
    if (-not $m.Success) { throw "AudioProc(""$proc"") not found in audiodata.scr" }
    $ins = ($add | Where-Object { $m.Groups[1].Value -notmatch [regex]::Escape($_) } | ForEach-Object { "`r`n    $_" }) -join ''
    $text.Substring(0, $m.Groups[1].Index + $m.Groups[1].Length) + $ins + $text.Substring($m.Groups[2].Index)
}
function Banks([string[]]$names) { $names | ForEach-Object { "LoadLocalisedAudioBank(""$_"")" } }
$new = Add-Lines $t 'map_default' (Banks 'slums_interior_quests_local')
$new = Add-Lines $new 'slums_interior' (Banks 'all_quests_local', 'common_local_2')
$dlcNote = ''
if ($DlcVoices) {
    $dlc = @()
    foreach ($dir in Get-ChildItem $Game -Directory -Filter 'DW_DLC*' | Sort-Object Name) {
        $sp = Join-Path $dir.FullName 'SpeechEn\Data'
        if (Test-Path $sp) { foreach ($f in Get-ChildItem $sp -Filter 'all_in_maps_local_*.csb') { $dlc += $f.BaseName } }
    }
    if ($dlc.Count) {
        $proc = "AudioProc(""randomiser_dlc_voices"")`r`n{`r`n" + (((Banks $dlc) | ForEach-Object { "    $_" }) -join "`r`n") + "`r`n}`r`n`r`n"
        $at = [regex]::Match($new, 'AudioProc\("map_default"\)').Index
        $new = $new.Substring(0, $at) + $proc + $new.Substring($at)
        $maps = [regex]::Matches($new, '(?s)AudioProc\("([^"]+)"\)\s*\{\s*CallProc\("map_default"\)\s*\}') | ForEach-Object { $_.Groups[1].Value } | Where-Object { $_ -ne 'chromed' -and $_ -notlike 'testmap*' }
        foreach ($p in @($maps) + 'slums_interior') { $new = Add-Lines $new $p @('CallProc("randomiser_dlc_voices")') }
        $dlcNote = " DLC voices: $($dlc.Count) banks ($($dlc -join ', ')) on $(@($maps).Count + 1) Harran maps."
    } else { $dlcNote = ' DLC voices: 0 (no DLC voice banks installed).' }
}
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
if (Test-Path $Out) { Remove-Item $Out }
$zip = [IO.Compression.ZipFile]::Open($Out, 'Create')
try { $w = $zip.CreateEntry('data/scripts/audio/audiodata.scr').Open(); $b = $latin1.GetBytes($new); $w.Write($b, 0, $b.Length); $w.Dispose() } finally { $zip.Dispose() }
"Voice banks shared: every Harran map also loads slums_interior_quests_local; slums_interior also loads all_quests_local and common_local_2.$dlcNote Wrote $(Split-Path $Out -Leaf)"
