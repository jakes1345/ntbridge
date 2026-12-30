# NTBridge - SYSTEM Boot Bridge for Normal (Non-Admin) Windows Logins
# Registered by install-runner.ps1 as an ONSTART Scheduled Task (NT AUTHORITY\SYSTEM).
# Copies <ESP>\NTBridge\handoff.ini -> C:\ProgramData\NTBridge\handoff.ini before user
# sign-in so an unelevated Windows user can launch games with zero UAC prompts, and
# syncs any prior C:\ProgramData\NTBridge\last_run.ini back to the ESP.

$ErrorActionPreference = "SilentlyContinue"

$localDir = "C:\ProgramData\NTBridge"
New-Item -ItemType Directory -Force -Path $localDir | Out-Null

# Ensure normal logged-in Users can read/consume handoff.ini and write last_run.ini
& icacls $localDir /grant "*S-1-5-32-545:(OI)(CI)M" /T /Q | Out-Null

$used = (Get-PSDrive -PSProvider FileSystem).Name
$letter = ('Z','Y','X','W','V','U','T','S','R','Q','P','O','N','M') | Where-Object { $_ -notin $used } | Select-Object -First 1
if (-not $letter) { exit 0 }

& mountvol "${letter}:" /S | Out-Null
try {
    $espDir = "${letter}:\NTBridge"
    $espHandoff = Join-Path $espDir "handoff.ini"
    $localHandoff = Join-Path $localDir "handoff.ini"
    $localLastRun = Join-Path $localDir "last_run.ini"

    if (Test-Path $localLastRun) {
        New-Item -ItemType Directory -Force -Path $espDir | Out-Null
        Copy-Item -Force -Path $localLastRun -Destination (Join-Path $espDir "last_run.ini")
    }

    if (Test-Path $espHandoff) {
        Copy-Item -Force -Path $espHandoff -Destination $localHandoff
        Remove-Item -Force -Path $espHandoff
    }
} finally {
    & mountvol "${letter}:" /D | Out-Null
}
