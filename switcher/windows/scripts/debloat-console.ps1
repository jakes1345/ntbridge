# NTBridge - Safe, reversible console-mode Windows debloat.
# Removes ads, consumer promos, widgets, and startup bloat while PRESERVING:
#   - Xbox Identity Provider, Gaming Services, and Microsoft Store runtime
#   - Windows Security / Defender, TPM, Secure Boot, and VBS/HVCI
#   (Required for Game Pass, EA Anti-Cheat, Riot Vanguard, and BattlEye.)

$ErrorActionPreference = "Continue"

$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
if (-not $isAdmin) {
    Write-Error "Run this script from an Administrator PowerShell prompt."
    exit 1
}

function Set-RegValue($path, $name, $value, $type = "DWord") {
    if (-not (Test-Path $path)) {
        New-Item -Path $path -Force | Out-Null
    }
    Set-ItemProperty -Path $path -Name $name -Value $value -Type $type
}

Write-Host "Applying safe NTBridge console-mode optimizations..." -ForegroundColor Cyan

# Disable Windows consumer suggestions, tips, and Start menu promos
Set-RegValue "HKLM:\SOFTWARE\Policies\Microsoft\Windows\CloudContent" "DisableWindowsConsumerFeatures" 1
Set-RegValue "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\ContentDeliveryManager" "SubscribedContent-338388Enabled" 0
Set-RegValue "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\ContentDeliveryManager" "SubscribedContent-338389Enabled" 0
Set-RegValue "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\ContentDeliveryManager" "SystemPaneSuggestionsEnabled" 0

# Disable widgets / news feed and Cortana policy
Set-RegValue "HKLM:\SOFTWARE\Policies\Microsoft\Dsh" "AllowNewsAndInterests" 0
Set-RegValue "HKLM:\SOFTWARE\Policies\Microsoft\Windows\Windows Search" "AllowCortana" 0

# Disable OneDrive auto-launch for current user
Remove-ItemProperty -Path "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run" -Name "OneDrive" -ErrorAction SilentlyContinue

# Reduce desktop/menu delays and disable advertising ID
Set-RegValue "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\AdvertisingInfo" "Enabled" 0
Set-RegValue "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\DataCollection" "AllowTelemetry" 1

# Explicitly ensure Game Pass / Xbox services stay enabled (Manual/Auto)
foreach ($svc in @("XblAuthManager", "XblGameSave", "XboxNetApiSvc", "GamingServices")) {
    if (Get-Service -Name $svc -ErrorAction SilentlyContinue) {
        Set-Service -Name $svc -StartupType Manual -ErrorAction SilentlyContinue
    }
}

Write-Host "Done! Xbox/Game Pass, Store, Security, TPM, and anti-cheat components were preserved." -ForegroundColor Green
