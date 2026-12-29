# NTBridge - Auto-discover installed Windows games (Steam, Xbox/Game Pass,
# Riot, Epic) and export them to <ESP>\NTBridge\win_library.json for `ntswitch sync`.
param(
    [string]$OutPath = ""
)

$ErrorActionPreference = "Continue"
$games = New-Object System.Collections.Generic.List[object]

# 1. Steam games via libraryfolders.vdf + appmanifest_*.acf
$steamRoots = @()
$steamKey = "HKCU:\Software\Valve\Steam"
if (Test-Path $steamKey) {
    $sp = (Get-ItemProperty -Path $steamKey -Name "SteamPath" -ErrorAction SilentlyContinue).SteamPath
    if ($sp) { $steamRoots += $sp }
}
$steamRoots += "C:\Program Files (x86)\Steam"

$libDirs = New-Object System.Collections.Generic.HashSet[string] ([StringComparer]::OrdinalIgnoreCase)
foreach ($root in $steamRoots) {
    if (-not (Test-Path $root)) { continue }
    [void]$libDirs.Add($root)
    $vdf = Join-Path $root "steamapps\libraryfolders.vdf"
    if (Test-Path $vdf) {
        Get-Content $vdf | ForEach-Object {
            if ($_ -match '"path"\s+"([^"]+)"') {
                $p = $matches[1] -replace '\\\\', '\'
                [void]$libDirs.Add($p)
            }
        }
    }
}

foreach ($lib in $libDirs) {
    $sa = Join-Path $lib "steamapps"
    if (-not (Test-Path $sa)) { continue }
    Get-ChildItem -Path $sa -Filter "appmanifest_*.acf" -ErrorAction SilentlyContinue | ForEach-Object {
        $txt = Get-Content $_.FullName -Raw
        $appid = if ($txt -match '"appid"\s+"(\d+)"') { $matches[1] } else { "" }
        $name  = if ($txt -match '"name"\s+"([^"]+)"') { $matches[1] } else { "" }
        if ($appid -and $name -and $name -notmatch "Steamworks|Proton|Steam Linux Runtime") {
            $games.Add([PSCustomObject]@{
                id       = "steam-$appid"
                name     = $name
                launcher = "steam"
                target   = "steam://rungameid/$appid"
                source   = "windows-steam"
                appid    = $appid
            })
        }
    }
}

# 2. Xbox / Microsoft Store / Game Pass apps via Get-StartApps
if (Get-Command Get-StartApps -ErrorAction SilentlyContinue) {
    Get-StartApps | Where-Object { $_.AppID -match '!' } | ForEach-Object {
        if ($_.Name -and $_.AppID -notmatch '^Microsoft\.(Windows|Edge|Office|OneDrive|Teams|YourPhone)') {
            $slug = ($_.Name.ToLower() -replace '[^a-z0-9]+', '-').Trim('-')
            $games.Add([PSCustomObject]@{
                id       = "xbox-$slug"
                name     = $_.Name
                launcher = "xbox"
                target   = $_.AppID
                source   = "windows-xbox"
            })
        }
    }
}

# 3. Riot Games (VALORANT)
if (Test-Path "C:\Riot Games\VALORANT\live\VALORANT.exe") {
    $games.Add([PSCustomObject]@{
        id            = "valorant"
        name          = "VALORANT"
        launcher      = "riot"
        target        = "riotclient://launch-product/valorant/live"
        watch_process = "VALORANT-Win64-Shipping.exe"
        source        = "windows-riot"
    })
}

# 4. Epic Games manifests
$epicDir = "C:\ProgramData\Epic\EpicGamesLauncher\Data\Manifests"
if (Test-Path $epicDir) {
    Get-ChildItem -Path $epicDir -Filter "*.item" -ErrorAction SilentlyContinue | ForEach-Object {
        try {
            $m = Get-Content $_.FullName -Raw | ConvertFrom-Json
            if ($m.DisplayName -and $m.AppName) {
                $slug = ($m.DisplayName.ToLower() -replace '[^a-z0-9]+', '-').Trim('-')
                $games.Add([PSCustomObject]@{
                    id       = "epic-$slug"
                    name     = $m.DisplayName
                    launcher = "epic"
                    target   = "com.epicgames.launcher://apps/$($m.AppName)?action=launch&silent=true"
                    source   = "windows-epic"
                })
            }
        } catch {}
    }
}

$json = @{
    version    = 1
    scanned_at = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    games      = $games
} | ConvertTo-Json -Depth 5

if ($OutPath) {
    $parent = Split-Path -Parent $OutPath
    if ($parent) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    Set-Content -Path $OutPath -Value $json -Encoding UTF8
    Write-Host "Wrote $($games.Count) game(s) to $OutPath" -ForegroundColor Green
    exit 0
}

# Mount ESP temporarily, write NTBridge\win_library.json, unmount cleanly.
$used = (Get-PSDrive -PSProvider FileSystem).Name
$letter = ('Z','Y','X','W','V','U','T','S','R','Q','P','O','N','M') | Where-Object { $_ -notin $used } | Select-Object -First 1
if (-not $letter) {
    Write-Error "No free drive letter available to mount EFI System Partition."
    exit 1
}

& mountvol "${letter}:" /S | Out-Null
try {
    $dir = "${letter}:\NTBridge"
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $dest = Join-Path $dir "win_library.json"
    Set-Content -Path $dest -Value $json -Encoding UTF8
    Write-Host "Exported $($games.Count) game(s) to $dest" -ForegroundColor Green
} finally {
    & mountvol "${letter}:" /D | Out-Null
}
