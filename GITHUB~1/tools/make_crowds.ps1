# Writes RandomiserHook\crowds.txt for the hook's crowd swap: every crowd zombie becomes a random zombie that has
# the same body as the crowd stand-in it replaces, so nothing deforms, shrinks or crashes.
#
# Why: the street crowd (data/scripts/common_crowd.scr) has two slots, Biter_Man (stand-in mesh zombie_man_a.msh)
# and Biter_Woman (zombie_woman.msh). When a crowd zombie comes close, the game gives the stand-in a preset and keeps
# the stand-in's body, size and colour. A preset meant for another body breaks it: 0.5.1 test, Gas Tank deformed,
# specials shrank, a male-only body on a female slot crashed (gamedll+0x5F9B55).
#
# A zombie preset's body comes from its m_VisRepresentationsPool (data/ai/ai_vis_representations.scr: a pool lists
# "mesh;skin;skin..." per map) or, for a few, an explicit MeshName. This keeps the presets whose body on Harran's
# maps ("Default" entry) is exactly the slot's stand-in mesh, of the matching gender, with a normal zombie AI.
#   Biter-type presets (m_Type 1) keep the original zombie's difficulty level ("+diff"): they scale like Biters.
#   Runner-type presets (m_Type 3: night walkers, aggressive biters) get their own base stats, like 2.0 does.
# Reads the game's files (the highest copy of each, as the game would load them); writes only -Out.
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\crowds.txt'),
    # 0.11 experiment: also special infected with their own bodies (2.0's crowd-safe specials). Male bodies go in
    # male crowd slots only (0.5.1: a Demolisher in a female slot crashed); the Screamer (female) in female slots.
    # Gas Tank left out (deformed in 0.5.1). The hook puts back their own scale after the crowd set-up.
    [switch]$Specials
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

# Sources in the order the game stacks them (later wins): base paks, DLC paks, then the hook's own paks.
$sources = @(Get-ChildItem (Join-Path $Game 'DW') -Filter 'Data*.pak' | Where-Object { $_.Name -match '^Data\d+\.pak$' } | Sort-Object Name)
# only the DLC paks mounted on every map (DataDLCnn_n.pak), not side-map paks like DW_DLC19\Data_ride.pak
$sources += @(Get-ChildItem $Game -Directory -Filter 'DW_DLC*' | ForEach-Object { Get-ChildItem $_.FullName -Filter 'DataDLC*.pak' | Where-Object { $_.Name -match '^DataDLC\d+_\d+\.pak$' } | Sort-Object Name })
$hookDir = Join-Path $Game 'RandomiserHook'
if (Test-Path $hookDir) { $sources += @(Get-ChildItem $hookDir -Filter '*.pak' | Sort-Object Name) }
function Read-Winning([string]$name) {
    $text = $null; $from = $null
    foreach ($p in $sources) {
        $z = [IO.Compression.ZipFile]::OpenRead($p.FullName)
        try {
            $e = $z.GetEntry($name)
            if ($e) { $r = New-Object IO.StreamReader($e.Open()); $text = $r.ReadToEnd(); $r.Dispose(); $from = $p.Name }
        } finally { $z.Dispose() }
    }
    if (-not $text) { throw "$name not found in the game's paks" }
    [pscustomobject]@{ Text = $text; From = $from }
}

# 1. The crowd slots: still the vanilla Biter_Man / Biter_Woman? (the 2.0 crowd option replaces them)
$crowd = Read-Winning 'data/scripts/common_crowd.scr'
$slotPresets = [regex]::Matches($crowd.Text, 'AIPreset\("([^"]+)"\)') | ForEach-Object { $_.Groups[1].Value }
$slotMeshes  = [regex]::Matches($crowd.Text, 'Meshes\("([^"]+)"') | ForEach-Object { $_.Groups[1].Value.ToLower() }
"Crowd slots ($($crowd.From)): $($slotPresets -join ', ') on $($slotMeshes -join ', ')"
if ($slotPresets.Count -lt 2 -or $slotPresets[0] -ne 'Biter_Man' -or $slotPresets[1] -ne 'Biter_Woman') {
    "The 2.0 crowd option has changed the crowd slots. The hook only changes Biter_Man / Biter_Woman crowd zombies,"
    "so set Crowds to Off in the 2.0 menu (and install again) for this to work. crowds.txt not written."
    exit 2
}
$manMesh = $slotMeshes[0]; $womanMesh = $slotMeshes[1]

# 2. Visual pools: pool name -> Default mesh
$vis = Read-Winning 'data/ai/ai_vis_representations.scr'
$poolMesh = @{}
foreach ($m in [regex]::Matches($vis.Text, '(?s)Pool\("([^"]+)"\)\s*\{(.*?)\n\}')) {
    $d = [regex]::Match($m.Groups[2].Value, '(?s)Maps\("Default;?"\)\s*\{\s*MeshAndSkins\("([^;"]+)')
    if ($d.Success) { $poolMesh[$m.Groups[1].Value.ToLower()] = $d.Groups[1].Value.ToLower() }
}

# 3. Zombie presets
$pre = Read-Winning 'data/presets/humanai.pre'
"Presets from $($pre.From), pools from $($vis.From)"
function Field([string]$body, [string]$f) { [regex]::Match($body, 'SetField\("' + $f + '",\s*"?([^"\)]*)"?\)').Groups[1].Value }
$skip = '^(BTZ_|Dead_Body|Quest_|DeadZone_|Stadium_|Hive_|Horde_|HR_|Jim$|Brian$|Izaak$)|Hangar|Mushroom|Miner|Nurker|Lurker|Stinger|liveops|Prologue|Transformation|GasTank|Goon|Viral|Enemy_|Friendly_'
$man = New-Object System.Collections.Generic.List[string]
$woman = New-Object System.Collections.Generic.List[string]
foreach ($m in [regex]::Matches($pre.Text, 'Preset\("([^"]+)"\)\s*\{')) {
    $name = $m.Groups[1].Value
    if ($name -match $skip) { continue }
    $s = $m.Index + $m.Length; $depth = 1; $k = $s
    while ($depth -gt 0 -and $k -lt $pre.Text.Length) { $c = $pre.Text[$k]; if ($c -eq '{') { $depth++ } elseif ($c -eq '}') { $depth-- }; $k++ }
    $body = $pre.Text.Substring($s, $k - $s - 1)
    $type = Field $body 'm_Type'
    if ($type -ne '1' -and $type -ne '3') { continue }
    $ai = Field $body 'm_CustomDataPreset'
    $mesh = (Field $body 'MeshName').ToLower()
    $pool = (Field $body 'm_VisRepresentationsPool').ToLower()
    $body3 = if ($mesh) { $mesh } elseif ($pool -and $poolMesh.ContainsKey($pool)) { $poolMesh[$pool] } else { '' }
    $gender = Field $body 'm_Gender'
    $scale = Field $body 'm_ForcedBodyScaleMax'
    if ($scale -and ([double]::Parse($scale, [Globalization.CultureInfo]::InvariantCulture) -lt 1.0 -or [double]::Parse($scale, [Globalization.CultureInfo]::InvariantCulture) -gt 1.2)) { continue }
    # nurker/lurker/stinger: Biters the game places in special spots (hiding, playing dead); 0.10.0 test: a crowd
    # zombie turned BiterNurker_Man crashed 0.23 s later in the crowd set-up (gamedll+0x30DA43, null read)
    if ($ai -match 'gastank|suicide|btz_|thug|npc|hive|nurker|lurker|stinger') { continue }
    $line = if ($type -eq '1') { "$name +diff" } else { $name }
    if ($body3 -eq $manMesh -and $gender -ne '1') { $man.Add($line) }
    elseif ($body3 -eq $womanMesh -and $gender -eq '1') { $woman.Add($line) }
}
# Easter-egg zombies with the Biter body but their own size (left out above by the size check): the Goomba from
# the Mario easter egg (BiterMushroom_Man: Biter_Man body, mushroom head, half size). Listed with its size, which the
# hook puts back after the crowd set-up (0.16). The Plants vs Zombies ones (Bucket_ZMan, TraficCone_ZMan) are
# normal size and already come in through the list above.
$eggLines = @()
foreach ($s in @(, @('man', 'BiterMushroom_Man'))) {   # the comma keeps a one-item list of pairs from being unrolled
    $m = [regex]::Match($pre.Text, 'Preset\("' + $s[1] + '"\)\s*\{')
    if (-not $m.Success) { "  ($($s[1]) not in this install, left out)"; continue }
    $st = $m.Index + $m.Length; $depth = 1; $k = $st
    while ($depth -gt 0 -and $k -lt $pre.Text.Length) { $c = $pre.Text[$k]; if ($c -eq '{') { $depth++ } elseif ($c -eq '}') { $depth-- }; $k++ }
    $b = $pre.Text.Substring($st, $k - $st - 1)
    $pool = (Field $b 'm_VisRepresentationsPool').ToLower(); $mesh = (Field $b 'MeshName').ToLower()
    $body3 = if ($mesh) { $mesh } elseif ($pool -and $poolMesh.ContainsKey($pool)) { $poolMesh[$pool] } else { '' }
    $want = if ($s[0] -eq 'man') { $manMesh } else { $womanMesh }
    if ($body3 -ne $want -or (Field $b 'm_Type') -ne '1') { "  ($($s[1]) has another body here ($body3), left out)"; continue }
    $lo = Field $b 'm_ForcedBodyScaleMin'; $hi = Field $b 'm_ForcedBodyScaleMax'
    $sc = if ($lo -and $hi) { ([double]::Parse($lo, [Globalization.CultureInfo]::InvariantCulture) + [double]::Parse($hi, [Globalization.CultureInfo]::InvariantCulture)) / 2 } else { 1.0 }
    $eggLines += ('{0} {1} +diff {2}' -f $s[0], $s[1], $sc.ToString('0.00', [Globalization.CultureInfo]::InvariantCulture))
}
$specialLines = @()
if ($Specials) {
    # 0.17.2: more types with the same bodies and AIs as the first seven (Goon, Toad, Demolisher, Bomber, Volatile,
    # Screamer), plus virals (survivor bodies; 2.0's Viral crowd is stable) and the day Bolter. Left out: quest, arena,
    # stationary, presentation and test versions, and Gas Tanks (deformed in 0.5.1). Presets missing in this install are
    # skipped. Normal crowd zombies are listed twice when specials are on, so specials stay about a third of a crowd.
    # Keep the hazmat ones (Goon_Hazmat, and the Bombers with their hazmat heads): the user likes the chaos (26 Nov).
    $specialSet = @(
        @('man', 'Goon_Slums'), @('man', 'Goon_OldTown'), @('man', 'Goon_Hazmat'), @('man', 'Goon_Poison'), @('man', 'Goon_Blisters'),
        @('man', 'Toad_OldTown'), @('man', 'Toad_Poison'), @('man', 'Toad_Slums'),
        @('man', 'Demolisher'), @('man', 'Demolisher_Blister'), @('man', 'DemolisherTough'), @('man', 'Demolisher_Prison'), @('man', 'Demolisher_Wasteland'),
        @('man', 'Bomber'), @('man', 'Bomber_Poison'), @('man', 'RunningBomber'),
        @('man', 'Volatile'), @('man', 'Volatile_Super'), @('man', 'Volatile_smaller'), @('man', 'Volatile_Blister'), @('man', 'Volatile_Halloween'),
        @('man', 'Viral_Man'), @('man', 'ViralBurn_Man'), @('man', 'ViralPoison_Man'), @('man', 'ViralBlister_Man'), @('man', 'Viral_RaisBandit'),
        @('man', 'Prime'),
        @('woman', 'Screamer'), @('woman', 'Viral_Woman'), @('woman', 'ViralBurn_Woman'), @('woman', 'ViralPoison_Woman'), @('woman', 'ViralBlister_Woman'))
    foreach ($s in $specialSet) {
        $m = [regex]::Match($pre.Text, 'Preset\("' + $s[1] + '"\)\s*\{')
        if (-not $m.Success) { "  (special $($s[1]) not in this install, left out)"; continue }
        $st = $m.Index + $m.Length; $depth = 1; $k = $st
        while ($depth -gt 0 -and $k -lt $pre.Text.Length) { $c = $pre.Text[$k]; if ($c -eq '{') { $depth++ } elseif ($c -eq '}') { $depth-- }; $k++ }
        $b = $pre.Text.Substring($st, $k - $st - 1)
        $lo = Field $b 'm_ForcedBodyScaleMin'; $hi = Field $b 'm_ForcedBodyScaleMax'
        $sc = if ($lo -and $hi) { ([double]::Parse($lo, [Globalization.CultureInfo]::InvariantCulture) + [double]::Parse($hi, [Globalization.CultureInfo]::InvariantCulture)) / 2 } else { 0 }
        $specialLines += ('{0} {1} special {2}' -f $s[0], $s[1], $sc.ToString('0.00', [Globalization.CultureInfo]::InvariantCulture))
    }
}
if (-not $man.Count -or -not $woman.Count) { "No matching presets found (men $($man.Count), women $($woman.Count)); crowds.txt not written."; exit 3 }

$lines = @(
    '# Written by tools\make_crowds.ps1 (Script Hook Menu: "Varied crowds"). Every crowd zombie becomes a random'
    "# zombie with the same body as its stand-in ($manMesh / $womanMesh). '+diff' keeps the zombie's difficulty level."
    "# Built from $($pre.From) (presets) and $($vis.From) (body pools). Press Apply again after a 2.0 install."
    'not_on prison, slums_btz_tutorial'
    ''
    "# Male crowd zombies ($($man.Count))"
) + ($man | ForEach-Object { "man $_" }) + @('', "# Female crowd zombies ($($woman.Count))") + ($woman | ForEach-Object { "woman $_" })
# with specials, normal zombies twice (each line is one equal chance), so specials stay about a third of a crowd
if ($specialLines.Count) { $lines += @('', '# Normal crowd zombies again (weight: listed twice while specials are on)') + ($man | ForEach-Object { "man $_" }) + ($woman | ForEach-Object { "woman $_" }) }
if ($eggLines.Count) { $lines += @('', '# Easter-egg zombies with the Biter body and their own size (the number): the Goomba') + $eggLines }
if ($specialLines.Count) { $lines += @('', '# Special infected (experimental, -Specials): own body, own base stats, own scale') + $specialLines }
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
[IO.File]::WriteAllLines($Out, $lines)
"Wrote crowds.txt: $($man.Count) male and $($woman.Count) female zombie types"
"  men:   $($man -join ', ')"
"  women: $($woman -join ', ')"
if ($eggLines.Count) { "  easter eggs: $(($eggLines | ForEach-Object { ($_ -split ' ')[1] }) -join ', ')" }
if ($specialLines.Count) { "  specials: $(($specialLines | ForEach-Object { ($_ -split ' ')[1] + ' (' + ($_ -split ' ')[0] + ')' }) -join ', ')" }
