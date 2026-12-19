# Compares the export table of the built proxy with Windows' own winmm.dll.
# Every name and ordinal must match.
param(
    [string]$Proxy = (Join-Path $PSScriptRoot '..\bin\winmm.dll'),
    [string]$Real  = "$env:SystemRoot\System32\winmm.dll"
)
$vc = Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC" | Sort-Object Name | Select-Object -Last 1
$dumpbin = Join-Path $vc.FullName 'bin\Hostx64\x64\dumpbin.exe'

function Get-Exports($path) {
    $list = @()
    foreach ($l in (& $dumpbin /exports /nologo $path)) {
        if ($l -match '^\s+(\d+)\s+[0-9A-F]+\s+[0-9A-F]{8}\s+(\S+)(\s+=\s+\S+)?\s*$') {
            $list += [pscustomobject]@{ Ordinal = [int]$matches[1]; Name = $matches[2]; Forward = '' }
        } elseif ($l -match '^\s+(\d+)\s+[0-9A-F]+\s+(\S+)\s+\(forwarded to (.+)\)\s*$') {
            $list += [pscustomobject]@{ Ordinal = [int]$matches[1]; Name = $matches[2]; Forward = $matches[3] }
        } elseif ($l -match '^\s+(\d+)\s+(?:[0-9A-F]{8}\s+)?\[NONAME\](?:\s+\(forwarded to (.+)\))?') {
            $list += [pscustomobject]@{ Ordinal = [int]$matches[1]; Name = '[NONAME]'; Forward = $matches[2] }
        }
    }
    return $list
}

$p = Get-Exports $Proxy
$r = Get-Exports $Real
$key = { '{0} {1}' -f $_.Ordinal, $_.Name }
$diff = Compare-Object ($r | ForEach-Object $key) ($p | ForEach-Object $key)
$notForwarded = $null
Write-Host ("Real winmm.dll exports:  {0}" -f $r.Count)
Write-Host ("Proxy winmm.dll exports: {0}" -f $p.Count)
if ($diff) { Write-Host 'MISMATCH (<= only in real, => only in proxy):'; $diff | Format-Table -AutoSize | Out-String | Write-Host }
if ($notForwarded) { Write-Host 'NOT FORWARDED:'; $notForwarded | Format-Table -AutoSize | Out-String | Write-Host }
if ($diff -or $notForwarded -or $p.Count -eq 0) { Write-Host 'Export check FAILED'; exit 1 }
Write-Host 'Export check passed: same names and ordinals as the Windows winmm.dll.'
exit 0
