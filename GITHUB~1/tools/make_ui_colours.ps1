# Builds RandomiserHook\ui_colours.pak: the game's interface in colours the player picked, or in rainbow colours.
#
# The interface screens (data/menu/*.xui in Data0.pak) are XML with 0xAARRGGBB colour values, the same values the 2.0
# mod's random "UI colours" option changes. Each colour value is put in a group by its hue (counted in 1.55's screens:
# about 2,100 orange, 1,100 red, 200 yellow-green, 130 green, 40 blue/purple values, and 4,000 white/grey):
#   orange   20-55 deg   the main accent: selections, highlights, the HUD's orange
#   red      330-20 deg  warnings, danger, low health, damage
#   lime     55-90 deg   yellow-greens
#   green    90-170 deg  greens
#   blue     170-330 deg blues and purples (few)
#   text     white and grey TEXT (not backgrounds), down to 25% brightness: the inventory and other list screens use
#            dim greys (ff6a625f, ff55504c, ff7f7f7f...) for unselected and secondary text (user, 25 Nov: inventory
#            text stayed grey when only text above 50% was changed). Dim text stays dimmer than bright text.
#   icons    HUD, radar, map and item icons: white/grey icon images get a colour tint (the same icon test as 2.0's
#            "Icons too": an image tint multiplies with the icon's own colours, so white icons take the colour fully)
# Custom (-Colours "orange=#3080ff;icons=#ffd000"): a group given a colour takes that colour's hue and saturation;
# each value keeps its own brightness relative to the group, and its transparency. Groups left out keep the game's.
# Rainbow (-Rainbow): every coloured value and white text (and with -Icons, every icon) takes a rainbow colour, one
# per interface element in the order they appear on the screen (red, orange, yellow, green, cyan, blue, violet,
# then round again), so each screen shows the whole spectrum. An element's hover/selection fades use its colour.
# Not animated: the screens' animations are driven by the game's code (named states), so a colour that keeps cycling
# isn't possible from these files.
# -AnimatedMenu (0.23): the main menu (data/menu/scr/menumain_pc.xui and menumain.xui) gets a full-screen, see-through
# layer of its own, behind the menu's elements, whose colour cycles red, yellow, green, cyan, blue, magenta and back
# for as long as the menu is open. The layer is a new group (G_RandomiserRainbow) holding a tinted "white" image and its
# own timeline with a self-repeating range (Loop@0 .. LoopEnd@360 goto Loop: the same pattern as the game's own
# looping groups, e.g. szablon_literek_crafting_.xui Idle..IdleLoop). Nothing the game's code looks up is moved:
# the main menu's buttons are built by code and T_GameVersion is found by name, so they're left exactly as they were.
# Can be used on its own or with -Rainbow / -Colours.
# Black backgrounds never change. Reads Data0.pak only; writes one pak to -Out (with ui_colours_mode.txt in it).
param(
    [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Dying Light',
    [string]$Out  = (Join-Path $PSScriptRoot '..\fix_out\RandomiserHook\ui_colours.pak'),
    [string]$Colours = '',
    [switch]$Rainbow,
    [switch]$Icons,
    [switch]$AnimatedMenu
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$inv = [Globalization.CultureInfo]::InvariantCulture

function Get-Hsv([int]$r, [int]$g, [int]$b) {
    $mx = [Math]::Max($r, [Math]::Max($g, $b)); $mn = [Math]::Min($r, [Math]::Min($g, $b)); $d = $mx - $mn
    $h = 0.0
    if ($d -gt 0) { $h = if ($mx -eq $r) { 60.0 * ((($g - $b) / [double]$d + 6) % 6) } elseif ($mx -eq $g) { 60.0 * (($b - $r) / [double]$d + 2) } else { 60.0 * (($r - $g) / [double]$d + 4) } }
    @{ H = $h; S = $(if ($mx) { $d / [double]$mx } else { 0.0 }); V = $mx / 255.0 }
}
function Get-Hex([int]$a, [double]$h, [double]$s, [double]$v) {
    $i = [int][Math]::Floor($h / 60) % 6; $f = $h / 60 - [Math]::Floor($h / 60)
    $p = $v * (1 - $s); $q = $v * (1 - $s * $f); $u = $v * (1 - $s * (1 - $f))
    $rgb = switch ($i) { 0 { $v, $u, $p } 1 { $q, $v, $p } 2 { $p, $v, $u } 3 { $p, $q, $v } 4 { $u, $p, $v } default { $v, $p, $q } }
    "{0:x2}{1:x2}{2:x2}{3:x2}" -f $a, [int][Math]::Round($rgb[0] * 255), [int][Math]::Round($rgb[1] * 255), [int][Math]::Round($rgb[2] * 255)
}

$pick = @{}
foreach ($part in ($Colours -split ';')) {
    if ($part -match '^\s*(orange|red|lime|green|blue|text|icons)\s*=\s*#?([0-9a-fA-F]{6})\s*$') {
        $hex = $Matches[2]
        $pick[$Matches[1].ToLower()] = Get-Hsv ([Convert]::ToInt32($hex.Substring(0, 2), 16)) ([Convert]::ToInt32($hex.Substring(2, 2), 16)) ([Convert]::ToInt32($hex.Substring(4, 2), 16))
    }
}
if (-not $Rainbow -and -not $pick.Count -and -not $AnimatedMenu) { "No colours chosen; nothing to build."; exit 2 }
# The animated main-menu layer: one key frame every 60 frames, alpha 0x38 (about 22%) so the menu stays readable.
$rainbowKeys = @('ff0000', 'ffff00', '00ff00', '00ffff', '0000ff', 'ff00ff', 'ff0000')
$keyXml = (0..6 | ForEach-Object { "<KeyFrame>`r`n<Time>$($_ * 60)</Time>`r`n<Interpolation>0</Interpolation>`r`n<Prop>0x38$($rainbowKeys[$_])</Prop>`r`n</KeyFrame>" }) -join "`r`n"
$menuLayer = @"
<AdvGroup>
<Properties>
<Id>G_RandomiserRainbow</Id>
<Width>1280.000000</Width>
<Height>720.000000</Height>
</Properties>
<MyImage>
<Properties>
<Id>I_RandomiserRainbow</Id>
<Width>1280.000000</Width>
<Height>720.000000</Height>
<ImagePath>white</ImagePath>
<Color>0x38ff0000</Color>
</Properties>
</MyImage>
<Timelines>
<NamedFrames>
<NamedFrame>
<Name>Loop</Name>
<Time>0</Time>
</NamedFrame>
<NamedFrame>
<Name>LoopEnd</Name>
<Time>360</Time>
<Command>goto</Command>
<CommandParams>Loop</CommandParams>
</NamedFrame>
</NamedFrames>
<Timeline>
<Id>I_RandomiserRainbow</Id>
<TimelineProp>Color</TimelineProp>
$keyXml
</Timeline>
</Timelines>
</AdvGroup>
"@
$script:menuDone = 0
# Puts the layer first inside the screen's XuiScene (drawn first = behind everything else on the screen).
function Add-MenuLayer([string]$text) {
    $m = [regex]::Match($text, '(?s)<XuiScene>\s*<Properties>.*?</Properties>\r?\n')
    if (-not $m.Success) { return $text }
    $script:menuDone++
    $text.Insert($m.Index + $m.Length, $menuLayer + "`r`n")
}
$doIcons = if ($Rainbow) { [bool]$Icons } else { $pick.ContainsKey('icons') }

function Get-Group([string]$tag, [int]$a, $c) {
    if ($a -eq 0) { return $null }
    if ($c.S -ge 0.15 -and $c.V -ge 0.1) {
        if ($c.H -ge 20 -and $c.H -lt 55) { return 'orange' }
        if ($c.H -ge 55 -and $c.H -lt 90) { return 'lime' }
        if ($c.H -ge 90 -and $c.H -lt 170) { return 'green' }
        if ($c.H -ge 170 -and $c.H -lt 330) { return 'blue' }
        return 'red'
    }
    if ($tag -eq 'TextColor' -and $c.V -ge 0.25) { return 'text' }
    $null
}
# The rainbow colour of the element being changed (set per element below); -1 = no element (use the colour's own band).
$script:hue = -1.0
$cache = @{}
function Convert-Colour([string]$tag, [string]$hex) {
    $key = "$tag$hex$($script:hue)".ToLower()
    if ($cache.ContainsKey($key)) { return $cache[$key] }
    $a = [Convert]::ToInt32($hex.Substring(0, 2), 16)
    $c = Get-Hsv ([Convert]::ToInt32($hex.Substring(2, 2), 16)) ([Convert]::ToInt32($hex.Substring(4, 2), 16)) ([Convert]::ToInt32($hex.Substring(6, 2), 16))
    $grp = Get-Group $tag $a $c
    $result = $hex
    if ($grp -and $Rainbow) {
        $h = if ($script:hue -ge 0) { $script:hue } else { $c.H }
        $s = 0.85; $v = $c.V
        if ($grp -eq 'text') { $s = 0.7; $v = if ($v -ge 0.5) { [Math]::Max($v, 0.85) } else { 0.6 } }   # dim text stays dimmer
        if ($tag -eq 'TextColor' -and $h -ge 200 -and $h -le 290) { $s = [Math]::Min($s, 0.55); $v = [Math]::Max($v, $(if ($c.V -ge 0.5) { 0.9 } else { 0.7 })) }   # deep blue text is unreadable on black
        $result = Get-Hex $a $h $s ([Math]::Max($v, 0.35))
    } elseif ($grp -and $pick.ContainsKey($grp)) {
        $p = $pick[$grp]
        $ref = if ($grp -eq 'text') { 1.0 } else { 0.85 }   # brightness relative to the group's usual brightness
        $nv = [Math]::Min(1.0, $c.V * $p.V / $ref)
        if ($grp -eq 'text') { $nv = [Math]::Max($nv, $(if ($c.V -ge 0.5) { 0.5 } else { 0.3 })) }   # text stays readable on the black backgrounds
        $result = Get-Hex $a $p.H $p.S $nv
    }
    $cache[$key] = $result
    $result
}

$script:changed = 0; $script:iconCount = 0
$valRx = New-Object Text.RegularExpressions.Regex('<(Color|TextColor|OutlineColor|ShadowColor|DropShadowColor|DefaultFontColor|m_CursorColor)>0x([0-9a-fA-F]{8})<')
$valEval = [Text.RegularExpressions.MatchEvaluator]{ param($m)
    $n = Convert-Colour $m.Groups[1].Value $m.Groups[2].Value
    if ($n -ine $m.Groups[2].Value) { $script:changed++ }
    "<$($m.Groups[1].Value)>0x$n<"
}
$keyRx = New-Object Text.RegularExpressions.Regex('(?s)<KeyFrame>.*?</KeyFrame>')
$propRx = New-Object Text.RegularExpressions.Regex('<Prop>([^<]*)</Prop>')
$propEval = [Text.RegularExpressions.MatchEvaluator]{ param($p)
    $tag = $script:names[$script:idx]; $script:idx++
    $v = $p.Groups[1].Value
    if ($v -notmatch '^0x[0-9a-fA-F]{8}$') { return $p.Value }
    $n = Convert-Colour $tag $v.Substring(2)
    if ($n -ine $v.Substring(2)) { $script:changed++ }
    "<Prop>0x$n</Prop>"
}
$keyEval = [Text.RegularExpressions.MatchEvaluator]{ param($k) $script:idx = 0; $propRx.Replace($k.Value, $propEval) }

# Rainbow: each element id on a screen gets the next colour (30 degrees on), in the order it first appears.
$script:idHue = @{}
function Set-ElementHue([string]$block) {
    if (-not $Rainbow) { return }
    $id = [regex]::Match($block, '<Id>([^<]*)</Id>').Groups[1].Value
    if (-not $id) { $script:hue = -1.0; return }
    if (-not $script:idHue.ContainsKey($id)) { $script:idHue[$id] = ($script:idHue.Count * 30.0 + $script:screenStart) % 360 }
    $script:hue = $script:idHue[$id]
}
# Icon tint (white/grey icon images only; images with their own colour keep the group colour above)
function Set-IconTint([string]$b) {
    if (-not $doIcons -or -not $b.Contains('<ImagePath>')) { return $b }
    $img = [regex]::Match($b, '<ImagePath>([^<]*)</ImagePath>').Groups[1].Value
    $id = [regex]::Match($b, '<Id>([^<]*)</Id>').Groups[1].Value
    if ($img -match '(?i)^(white|black)$|mask|matte|stroke|_bg|back') { return $b }
    if ($img -notmatch '(?i)^(map_|obj_|poi_|stat_|elemental|crosshair|coop_|player_|hud_|grenade|fuel|timer|hive|voice|hint_icon|skills_|item_|weapon_|component|star|car_)' -and $id -notmatch 'Icon') { return $b }
    $existing = [regex]::Match($b, '<Color>0x([0-9a-fA-F]{8})</Color>')
    $alpha = 'ff'; $level = 1.0
    if ($existing.Success) {
        $hex = $existing.Groups[1].Value; $alpha = $hex.Substring(0, 2)
        $c = Get-Hsv ([Convert]::ToInt32($hex.Substring(2, 2), 16)) ([Convert]::ToInt32($hex.Substring(4, 2), 16)) ([Convert]::ToInt32($hex.Substring(6, 2), 16))
        if ($alpha -eq '00' -or $c.V -lt 40 / 255.0 -or $c.S -ge 0.15) { return $b }   # invisible, black, or already coloured
        $level = $c.V
    }
    $tint = if ($Rainbow) { Get-Hex ([Convert]::ToInt32($alpha, 16)) $(if ($script:hue -ge 0) { $script:hue } else { 0 }) 0.75 $level }
            else { $p = $pick['icons']; Get-Hex ([Convert]::ToInt32($alpha, 16)) $p.H $p.S ([Math]::Min(1.0, $level * $p.V)) }
    $script:iconCount++
    if ($existing.Success) { return $b.Replace($existing.Value, "<Color>0x$tint</Color>") }
    $b.Replace('</ImagePath>', "</ImagePath>`r`n<Color>0x$tint</Color>")
}
# One pass over a screen: an element's <Properties>, a <Timeline> (an element's animation), or a lone colour value.
$blockRx = New-Object Text.RegularExpressions.Regex('(?s)<Properties>.*?</Properties>|<Timeline>.*?</Timeline>|<(?:Color|TextColor|OutlineColor|ShadowColor|DropShadowColor|DefaultFontColor|m_CursorColor)>0x[0-9a-fA-F]{8}<')
$blockEval = [Text.RegularExpressions.MatchEvaluator]{ param($m)
    $v = $m.Value
    if ($v.StartsWith('<Properties>')) {
        Set-ElementHue $v
        $new = Set-IconTint ($valRx.Replace($v, $valEval))
        $script:hue = -1.0
        return $new
    }
    if ($v.StartsWith('<Timeline>')) {
        if (-not $v.Contains('<Prop>0x')) { return $v }
        Set-ElementHue $v
        $script:names = @([regex]::Matches($v, '<TimelineProp>([^<]*)</TimelineProp>') | ForEach-Object { $_.Groups[1].Value })
        $new = $keyRx.Replace($v, $keyEval)
        $script:hue = -1.0
        return $new
    }
    $valRx.Replace($v, $valEval)
}

$utf8 = New-Object Text.UTF8Encoding($false)
$src = [IO.Compression.ZipFile]::OpenRead((Join-Path $Game 'DW\Data0.pak'))
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
if (Test-Path $Out) { Remove-Item $Out }
$zip = [IO.Compression.ZipFile]::Open($Out, 'Create')
$files = 0; $screen = 0
try {
    foreach ($e in @($src.Entries | Where-Object { $_.FullName -like 'data/menu/*.xui' -and $_.FullName -notmatch '^data/menu/(editor|xuieditor)/' })) {
        $rd = New-Object IO.StreamReader($e.Open(), $utf8); $t = $rd.ReadToEnd(); $rd.Dispose()
        if ($t.Contains([char]0xFFFD)) { continue }   # not UTF-8: couldn't be written back unchanged
        $script:idHue = @{}; $script:screenStart = ($screen * 90.0) % 360; $screen++
        $new = if ($Rainbow -or $pick.Count) { $blockRx.Replace($t, $blockEval) } else { $t }
        if ($AnimatedMenu -and $e.FullName -match '^data/menu/scr/menumain(_pc)?\.xui$') { $new = Add-MenuLayer $new }
        if ([string]::Equals($new, $t)) { continue }
        $w = $zip.CreateEntry($e.FullName).Open(); $bytes = $utf8.GetBytes($new); $w.Write($bytes, 0, $bytes.Length); $w.Dispose()
        $files++
    }
    $mode = if ($Rainbow) { "rainbow$(if ($Icons) { ' icons' })" } elseif ($pick.Count) { 'custom' } else { 'none' }
    if ($AnimatedMenu) { $mode += "`r`nanimated" }
    $w = $zip.CreateEntry('ui_colours_mode.txt').Open(); $bytes = $utf8.GetBytes($mode); $w.Write($bytes, 0, $bytes.Length); $w.Dispose()
} finally { $zip.Dispose(); $src.Dispose() }
$what = if ($AnimatedMenu -and -not $Rainbow -and -not $pick.Count) { "Animated main menu only" } elseif ($Rainbow) { 'Rainbow UI' + $(if ($Icons) { ' + icons' }) } else { "Custom UI colours ($((@($pick.Keys) | Sort-Object) -join ', '))" }
"${what}: $($script:changed) colour values changed and $($script:iconCount) icons tinted in $files screens$(if ($AnimatedMenu) { "; animated rainbow layer added to $($script:menuDone) main menu screens" }). Wrote $(Split-Path $Out -Leaf)"
