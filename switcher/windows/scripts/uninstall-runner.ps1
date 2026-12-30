# NTBridge - Uninstall Console-Mode Windows Runner and restore explorer.exe
param(
    [switch]$SystemWide
)

$ErrorActionPreference = "Stop"

$userReg = "HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon"
if (Test-Path $userReg) {
    Remove-ItemProperty -Path $userReg -Name "Shell" -ErrorAction SilentlyContinue
}

if ($SystemWide) {
    $sysReg = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon"
    if (Test-Path $sysReg) {
        Set-ItemProperty -Path $sysReg -Name "Shell" -Value "explorer.exe" -Type String
    }
}

Unregister-ScheduledTask -TaskName "NTBridge-ESP-Bridge" -Confirm:$false -ErrorAction SilentlyContinue

$installDir = "C:\Program Files\NTBridge"
if (Test-Path $installDir) {
    Remove-Item -Recurse -Force -Path $installDir
}

Write-Host "NTBridge runner removed, ESP bridge task unregistered, and Windows Shell restored to explorer.exe." -ForegroundColor Green
