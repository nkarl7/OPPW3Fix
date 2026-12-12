<#
In-game smoke test: launches the game through Steam with a test ini, lets
the mod run its smoke timeline (OPPW3Fix.smoketest marker: rebuild the
display at 12 s, measure the frame rate, end the game at 25 s), then checks
the log. One pass per frame rate.

  pwsh tests/smoke_test.ps1                     # FrameRate 60, 0 (monitor), then 30
  pwsh tests/smoke_test.ps1 -FrameRates 60 -NoInstall

The user's OPPW3Fix.ini is backed up and always restored. Needs Steam
running. Logs of each pass: build/smoke/.
#>
param(
    [int[]]$FrameRates = @(60, 0, 30),
    [string]$GameDir = "C:\Program Files (x86)\Steam\steamapps\common\OPPW3",
    [int]$AppId = 331600,
    [int]$StartTimeout = 60,   # s for oppw3.exe to appear
    [int]$RunTimeout = 120,    # s for the game to end itself after it appeared
    [switch]$NoInstall         # test the .asi already in the game folder
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$ini = Join-Path $GameDir 'OPPW3Fix.ini'
$backup = Join-Path $GameDir 'OPPW3Fix.ini.smoke-backup'
$marker = Join-Path $GameDir 'OPPW3Fix.smoketest'
$log = Join-Path $GameDir 'OPPW3Fix.log'
$outDir = Join-Path $repo 'build\smoke'

# Lines a healthy start must log (everything the mod installs before the title).
$required = [ordered]@{
    'loaded'           = 'OPPW3Fix v\S+ loaded into'
    'native res'       = 'Native resolution: table at'
    'borderless'       = 'Main window: .* borderless'
    'shadows'          = 'Shadow resolution: \d+x\d+ \(code at'
    'skip logos'       = 'SkipIntro: startup logos skipped \(the DLC check stays\)'
    'autoload'         = 'AutoLoadOnStart: save prompts skipped'
    'display rebuild'  = 'Display: live rebuild available'
    'title reached'    = 'Display: title screen reached'
    'input'            = 'Input: DirectInput hooked'
    'frame pacing'     = 'Frame rate: pacing the main clock'
    'DispUnit follows' = 'Frame rate: the game.s own frame rate option follows FrameRate'
    'loading counters' = 'Frame rate: loading screen counters at 9 places'
    'menu key'         = 'Menu: key \w+ ready'
    'welcome notice'   = 'Menu: welcome notice shown'
    'smoke mode'       = 'SMOKE: test mode on'
    'rebuild run'      = 'SMOKE: display rebuild requested'
    'finished'         = 'SMOKE: done'
}

if (Get-Process oppw3 -ErrorAction SilentlyContinue) { throw 'The game is running: close it first.' }
if (-not (Get-Process steam -ErrorAction SilentlyContinue)) { throw 'Steam is not running.' }
if (-not $NoInstall) {
    $asi = Join-Path $repo 'build\Release\OPPW3Fix.asi'
    if (-not (Test-Path $asi)) { throw "Build first: $asi not found" }
    Copy-Item $asi $GameDir -Force
    Write-Host "Installed $asi"
}
New-Item -ItemType Directory -Force $outDir | Out-Null

$results = @()
$hadIni = Test-Path $ini
if ($hadIni) { Copy-Item $ini $backup -Force }
try {
    foreach ($fps in $FrameRates) {
        Write-Host "`n=== FrameRate = $fps ==="
        # Test ini: the shipped defaults, Verbose on, this frame rate.
        $text = Get-Content (Join-Path $repo 'dist\OPPW3Fix.ini') -Raw
        $text = $text -replace '(?m)^Verbose = \w+', 'Verbose = true' -replace '(?m)^FrameRate = \d+', "FrameRate = $fps"
        Set-Content $ini $text -NoNewline
        Set-Content $marker 'smoke test' -NoNewline
        $started = Get-Date

        Start-Process "steam://rungameid/$AppId"
        $proc = $null
        while (-not $proc -and ((Get-Date) - $started).TotalSeconds -lt $StartTimeout) {
            Start-Sleep -Milliseconds 500
            $proc = Get-Process oppw3 -ErrorAction SilentlyContinue | Select-Object -First 1
        }
        $verdict = 'PASS'; $notes = @()
        if (-not $proc) {
            $verdict = 'FAIL'; $notes += "game did not start within $StartTimeout s"
        } elseif (-not $proc.WaitForExit($RunTimeout * 1000)) {
            $verdict = 'FAIL'; $notes += "HANG: still running after $RunTimeout s, killed"
            Stop-Process -Id $proc.Id -Force
            Start-Sleep 2
        }
        Start-Sleep 1
        $copy = Join-Path $outDir "framerate-$fps.log"
        if (Test-Path $log) { Copy-Item $log $copy -Force } else { Set-Content $copy '' }
        $lines = Get-Content $copy

        foreach ($k in $required.Keys) {
            if (-not ($lines -match $required[$k])) { $verdict = 'FAIL'; $notes += "missing: $k" }
        }
        foreach ($l in $lines -match '\] \[(warning|error|critical)\] ') { $verdict = 'FAIL'; $notes += $l.Substring(15) }
        $done = $lines -match 'SMOKE: done, ([\d.]+) fps .*\(FrameRate (\d+), monitor (\d+) Hz\)' | Select-Object -First 1
        if ($done -and $done -match 'SMOKE: done, ([\d.]+) fps .*\(FrameRate (\d+), monitor (\d+) Hz\)') {
            $measured = [double]$Matches[1]
            $target = if ([int]$Matches[2] -gt 0) { [int]$Matches[2] } else { [int]$Matches[3] }
            $notes += ('{0:N1} fps, target {1}' -f $measured, $target)
            if ($measured -lt 0.95 * $target -or $measured -gt 1.02 * $target) {
                $verdict = 'FAIL'; $notes += 'frame rate off target (title screen should hold it)'
            }
        }
        Write-Host "$verdict  FrameRate=$fps  $($notes -join '; ')"
        $results += [pscustomobject]@{ FrameRate = $fps; Result = $verdict; Notes = ($notes -join '; '); Log = $copy }
    }
} finally {
    Remove-Item $marker -ErrorAction SilentlyContinue
    if ($hadIni) { Move-Item $backup $ini -Force } else { Remove-Item $ini -ErrorAction SilentlyContinue }
    Write-Host "`nRestored the game folder's OPPW3Fix.ini"
}
$results | Format-Table -AutoSize -Wrap
if ($results.Result -contains 'FAIL') { exit 1 } else { exit 0 }
