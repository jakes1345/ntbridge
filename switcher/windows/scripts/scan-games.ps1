# NTBridge - Auto-discover installed Windows games (Steam, Xbox/Game Pass,
# Riot, Epic, Battlestate Games Launcher, Rockstar Games Launcher) and export
# them to <ESP>\NTBridge\win_library.json for `ntswitch sync`.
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

# 5. Battlestate Games Launcher (Escape from Tarkov bought outside Steam).
#    A Steam copy (appid 3932890) is already listed above and launches through Steam.
$uninstallEntries = @()
foreach ($root in @(
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall",
        "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall")) {
    if (Test-Path $root) {
        $uninstallEntries += Get-ChildItem -Path $root -ErrorAction SilentlyContinue |
            ForEach-Object { Get-ItemProperty -Path $_.PSPath -ErrorAction SilentlyContinue }
    }
}

if (-not ($games | Where-Object { $_.appid -eq "3932890" })) {
    $bsgCandidates = @()
    foreach ($e in $uninstallEntries) {
        if ($e.DisplayName -like "Battlestate Games Launcher*" -and $e.InstallLocation) {
            $bsgCandidates += (Join-Path $e.InstallLocation "BsgLauncher.exe")
        }
    }
    $bsgCandidates += "C:\Battlestate Games\BsgLauncher\BsgLauncher.exe"
    if ($env:ProgramFiles) { $bsgCandidates += (Join-Path $env:ProgramFiles "BsgLauncher\BsgLauncher.exe") }
    $bsgExe = $bsgCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($bsgExe) {
        $games.Add([PSCustomObject]@{
            id            = "escape-from-tarkov"
            name          = "Escape from Tarkov"
            launcher      = "exe"
            target        = $bsgExe
            workdir       = (Split-Path -Parent $bsgExe)
            watch_process = "EscapeFromTarkov.exe,EscapeFromTarkovArena.exe"
            source        = "windows-bsg"
        })
    }
}

# 6. Rockstar Games Launcher copies of GTA V. Steam and Epic copies are listed
#    above; Rockstar records those under InstallFolderSteam / InstallFolderEpic,
#    so only the plain InstallFolder value is read here.
$rockstarLauncher = ""
$gtaFolders = New-Object System.Collections.Generic.HashSet[string] ([StringComparer]::OrdinalIgnoreCase)
foreach ($root in @("HKLM:\SOFTWARE\WOW6432Node\Rockstar Games", "HKLM:\SOFTWARE\Rockstar Games")) {
    if (-not (Test-Path $root)) { continue }
    Get-ChildItem -Path $root -ErrorAction SilentlyContinue | ForEach-Object {
        $folder = (Get-ItemProperty -Path $_.PSPath -ErrorAction SilentlyContinue).InstallFolder
        if (-not $folder) { return }
        if ($_.PSChildName -eq "Launcher") {
            $exe = Join-Path $folder "Launcher.exe"
            if (Test-Path $exe) { $rockstarLauncher = $exe }
        } else {
            [void]$gtaFolders.Add($folder.TrimEnd('\'))
        }
    }
}

$gtaEditions = @(
    @{ exe = "GTA5_Enhanced.exe"; id = "gta-v-enhanced"; name = "Grand Theft Auto V Enhanced"; appid = "3240220" },
    @{ exe = "GTA5.exe";          id = "gta-v-legacy";   name = "Grand Theft Auto V Legacy";   appid = "271590" }
)
foreach ($folder in $gtaFolders) {
    foreach ($ed in $gtaEditions) {
        if (-not (Test-Path (Join-Path $folder $ed.exe))) { continue }
        $enhanced = ($ed.id -eq "gta-v-enhanced")
        $already = $games | Where-Object {
            $_.id -eq $ed.id -or $_.appid -eq $ed.appid -or
            ($_.source -eq "windows-epic" -and $_.name -like "Grand Theft Auto V*" -and (($_.name -like "*Enhanced*") -eq $enhanced))
        }
        if ($already) { continue }

        $playExe = Join-Path $folder "PlayGTAV.exe"
        if (Test-Path $playExe) {
            $target = $playExe
            $launchArgs = ""
        } elseif ($rockstarLauncher) {
            $target = $rockstarLauncher
            $launchArgs = "-launchTitleInFolder `"$folder`""
        } else {
            continue
        }
        $games.Add([PSCustomObject]@{
            id            = $ed.id
            name          = $ed.name
            launcher      = "exe"
            target        = $target
            args          = $launchArgs
            workdir       = $folder
            watch_process = $ed.exe
            source        = "windows-rockstar"
        })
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
