# NTBridge - Install Console-Mode Windows Runner (preserves normal Windows login)
# Must be run in an elevated PowerShell prompt on the Windows gaming partition.
param(
    [switch]$SystemWide,
    [string]$RunnerPath = "$PSScriptRoot\ntbridge-win-runner.exe"
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
if (-not $isAdmin) {
    Write-Error "Run this script from an Administrator PowerShell prompt."
    exit 1
}

if (-not (Test-Path $RunnerPath)) {
    Write-Error "Runner binary not found at: $RunnerPath"
    exit 1
}

$installDir = "C:\Program Files\NTBridge"
New-Item -ItemType Directory -Force -Path $installDir | Out-Null
$dest = Join-Path $installDir "ntbridge-win-runner.exe"
Copy-Item -Force -Path $RunnerPath -Destination $dest

$syncSrc = Join-Path $PSScriptRoot "sync-esp-handoff.ps1"
if (Test-Path $syncSrc) {
    $syncDest = Join-Path $installDir "sync-esp-handoff.ps1"
    Copy-Item -Force -Path $syncSrc -Destination $syncDest

    # Register SYSTEM startup task so unelevated normal logins can read handoff.ini
    # from C:\ProgramData\NTBridge without mountvol admin prompts.
    $action = New-ScheduledTaskAction -Execute "powershell.exe" -Argument "-NoProfile -ExecutionPolicy Bypass -File `"$syncDest`""
    $trigger = New-ScheduledTaskTrigger -AtStartup
    $principal = New-ScheduledTaskPrincipal -UserId "NT AUTHORITY\SYSTEM" -LogonType ServiceAccount -RunLevel Highest
    Register-ScheduledTask -TaskName "NTBridge-ESP-Bridge" -Action $action -Trigger $trigger -Principal $principal -Force | Out-Null
}

$dataDir = "C:\ProgramData\NTBridge"
New-Item -ItemType Directory -Force -Path $dataDir | Out-Null
& icacls $dataDir /grant "*S-1-5-32-545:(OI)(CI)M" /T /Q | Out-Null

if ($SystemWide) {
    $regPath = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon"
} else {
    $regPath = "HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon"
}
if (-not (Test-Path $regPath)) {
    New-Item -Path $regPath -Force | Out-Null
}
Set-ItemProperty -Path $regPath -Name "Shell" -Value "`"$dest`"" -Type String

# Disable Windows Fast Startup (hiberboot) so shared ESP writes and UEFI BootNext
# always take effect cleanly across Linux <-> Windows switches.
$powerPath = "HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power"
if (Test-Path $powerPath) {
    Set-ItemProperty -Path $powerPath -Name "HiberbootEnabled" -Value 0 -Type DWord
}

Write-Host ""
Write-Host "NTBridge Console-Mode Runner installed successfully!" -ForegroundColor Green
Write-Host "  Binary:      $dest"
Write-Host "  Scope:       $(if ($SystemWide) { 'System-Wide (HKLM)' } else { 'Current User (HKCU)' })"
Write-Host "  Login Mode:  Normal Windows sign-in preserved (SYSTEM ESP bridge registered)"
Write-Host "  FastBoot:    Disabled (HiberbootEnabled=0)"
Write-Host ""
Write-Host "Safety escape hatches:" -ForegroundColor Yellow
Write-Host "  - Hold Left Shift or F8 at sign-in to open normal Windows Desktop (explorer.exe)."
Write-Host "  - Booting without a valid handoff.ini always opens normal Windows Desktop."
Write-Host "  - Run uninstall-runner.ps1 anytime to restore explorer.exe."
