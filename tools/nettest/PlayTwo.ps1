# Two copies of the game on one PC, joined to each other, for trying co-op,
# counter-op or Combat Sim alone before playing with other people.
#
# Left window:  hosts. Keyboard and mouse (it ignores controllers).
#               With co-op or counter-op it opens the mission list.
# Right window: joins 127.0.0.1. Controller, which works without clicking it.
#               No music (sound effects stay), so the two don't play it twice.
#
# Each copy keeps its own save and settings in two-host\ and two-pad\ in this
# folder. The first run copies your own settings and agents into both, so the
# same agent and unlocks are there; after that they are left alone except for
# the window size and position, which are set for your screen each time.
#
# Started by PlayTwo.bat, which asks what to host: co-op, counter-op or Combat
# Simulator. -Mode coop|anti|combat skips the question; -NoUpdate skips the
# update check.

param([switch]$NoUpdate, [string]$Mode = '')

$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

if (-not $NoUpdate -and -not (Test-Path noupdate.txt)) {
	& powershell -NoProfile -ExecutionPolicy Bypass -File Update.ps1
}

if (-not $Mode) {
	Write-Host ''
	Write-Host '  What should the left window host?'
	Write-Host '    1  Co-Operative mission'
	Write-Host '    2  Counter-Operative mission (left is Joanna, right is a guard)'
	Write-Host '    3  Combat Simulator'
	Write-Host ''
	$k = Read-Host '  Press 1, 2 or 3 and Enter (just Enter = 1)'
	$Mode = switch ($k.Trim()) { '2' { 'anti' } '3' { 'combat' } default { 'coop' } }
}

# real pixels, not scaled ones
Add-Type @'
using System.Runtime.InteropServices;
public static class PdTwoDpi { [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); }
'@
[void][PdTwoDpi]::SetProcessDPIAware()
Add-Type -AssemblyName System.Windows.Forms
$area = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea

# window frame and title bar around the game's picture
$frameX = 8
$titleY = 31
$w = [int]($area.Width / 2) - 2 * $frameX
$h = [int]($area.Height) - $titleY - $frameX - 4
if ($h -gt [int]($w * 3 / 4) + 200) { $h = [int]($w * 3 / 4) + 200 }

function Set-IniValue([string[]]$lines, [string]$key, [string]$value) {
	$found = $false
	$out = foreach ($l in $lines) {
		if ($l -match "^$key=") { $found = $true; "$key=$value" } else { $l }
	}
	if (-not $found) { $out = @($out) + "$key=$value" }
	return ,$out
}

function Initialize-Copy([string]$dir, [hashtable]$set) {
	if (-not (Test-Path $dir)) {
		New-Item -ItemType Directory $dir | Out-Null
		foreach ($f in 'pd.ini', 'eeprom.bin', 'mpsetups.bin') {
			if (Test-Path $f) { Copy-Item $f $dir }
		}
	}
	$ini = Join-Path $dir 'pd.ini'
	$lines = @()
	if (Test-Path $ini) { $lines = Get-Content -LiteralPath $ini }
	foreach ($k in $set.Keys) { $lines = Set-IniValue $lines $k $set[$k] }
	Set-Content -LiteralPath $ini -Value $lines -Encoding ASCII
}

$video = @{ DefaultFullscreen = '0'; DefaultMaximize = '0'; CenterWindow = '0'; DefaultWidth = "$w"; DefaultHeight = "$h" }
Initialize-Copy 'two-host' $video
$pad = $video.Clone(); $pad['MouseEnabled'] = '0'
Initialize-Copy 'two-pad' $pad

$hostDir = (Resolve-Path 'two-host').Path
$padDir = (Resolve-Path 'two-pad').Path
$x1 = $area.Left + $frameX
$x2 = $area.Left + [int]($area.Width / 2) + $frameX
$y = $area.Top + $titleY

$exe = Join-Path $PSScriptRoot 'pd.x86_64.exe'
Start-Process $exe -ArgumentList @('--savedir', "`"$hostDir`"", '--logfile', "`"$hostDir\pd.log`"", '--profile', '0', '--host', '--host-mode', $Mode,
	'--net-name', 'Keyboard', '--no-gamepads', '--window-x', "$x1", '--window-y', "$y")
Start-Sleep -Seconds 5
Start-Process $exe -ArgumentList @('--savedir', "`"$padDir`"", '--logfile', "`"$padDir\pd.log`"", '--profile', '0', '--connect', '127.0.0.1',
	'--net-name', 'Controller', '--gamepad-background', '--no-music', '--window-x', "$x2", '--window-y', "$y")
