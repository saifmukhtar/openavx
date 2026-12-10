#Requires -Version 5.1
param(
    [switch]$Uninstall,
    [switch]$Alpha,
    [switch]$Beta,
    [switch]$Rc,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$ExtraArgs
)

$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$Repo = 'saifmukhtar/openavx'
$Version = $env:OPENAVX_VERSION
$CustomPrefix = $env:OPENAVX_PREFIX
$UninstallFlag = $Uninstall.IsPresent -or ($env:OPENAVX_UNINSTALL -eq '1') -or ($ExtraArgs -contains '--uninstall')
$Channel = ''
if ($env:OPENAVX_CHANNEL -match '^(alpha|beta|rc)$') { $Channel = $Matches[1] }
if ($Alpha.IsPresent -or ($env:OPENAVX_ALPHA -eq '1') -or ($ExtraArgs -contains '--alpha')) { $Channel = 'alpha' }
if ($Beta.IsPresent -or ($env:OPENAVX_BETA -eq '1') -or ($ExtraArgs -contains '--beta')) { $Channel = 'beta' }
if ($Rc.IsPresent -or ($env:OPENAVX_RC -eq '1') -or ($ExtraArgs -contains '--rc')) { $Channel = 'rc' }

# ---------------------------------------------------------------------------
# 1. Detect Architecture
# ---------------------------------------------------------------------------
$ArchRaw = $env:PROCESSOR_ARCHITECTURE
if ($env:PROCESSOR_ARCHITEW6432) {
    $ArchRaw = $env:PROCESSOR_ARCHITEW6432
}
try {
    $ArchRaw = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
} catch {
}

switch -Regex ($ArchRaw) {
    '^(X64|AMD64|x86_64|x64)$' {
        $Arch = 'x86_64'
        $HasPrebuilt = $true
    }
    '^(Arm64|ARM64|aarch64)$' {
        $Arch = 'arm64'
        $HasPrebuilt = $false
    }
    '^(X86|x86)$' {
        $Arch = 'x86'
        $HasPrebuilt = $false
    }
    default {
        $Arch = $ArchRaw.ToLowerInvariant()
        $HasPrebuilt = $false
    }
}

# ---------------------------------------------------------------------------
# 2. Interactive Arrow-Key Selection Helper
# ---------------------------------------------------------------------------
function Select-Menu {
    param(
        [int]$DefaultIndex = 1,
        [string[]]$Options
    )

    if (-not $Options -or $Options.Count -eq 0) {
        return 0
    }

    $isInteractive = $false
    try {
        $isInteractive = [Environment]::UserInteractive -and -not [Console]::IsInputRedirected -and $Host.UI.RawUI
    } catch {
        $isInteractive = $false
    }

    if (-not $isInteractive) {
        return $DefaultIndex
    }

    $selected = $DefaultIndex
    $count = $Options.Count

    function Draw-Menu {
        param([int]$Current, [string[]]$Items)
        for ($i = 0; $i -lt $Items.Count; $i++) {
            $idx = $i + 1
            if ($idx -eq $Current) {
                Write-Host "  > $($Items[$i])" -ForegroundColor Cyan
            } else {
                Write-Host "    $($Items[$i])"
            }
        }
    }

    Write-Host ""
    Write-Host "Choose installation method (Up/Down arrows + Enter):"
    Draw-Menu -Current $selected -Items $Options
    $startTop = [Math]::Max(0, [Console]::CursorTop - $Options.Count)

    while ($true) {
        $key = [Console]::ReadKey($true)
        switch ($key.Key) {
            'UpArrow' {
                $selected = if ($selected -gt 1) { $selected - 1 } else { $count }
            }
            'DownArrow' {
                $selected = if ($selected -lt $count) { $selected + 1 } else { 1 }
            }
            'K' {
                $selected = if ($selected -gt 1) { $selected - 1 } else { $count }
            }
            'J' {
                $selected = if ($selected -lt $count) { $selected + 1 } else { 1 }
            }
            'Enter' {
                Write-Host ""
                return $selected
            }
            'Escape' {
                Write-Host ""
                return $count
            }
            default {
                if ($key.KeyChar -ge '1' -and $key.KeyChar -le '9') {
                    $num = [int]::Parse($key.KeyChar.ToString())
                    if ($num -le $count) {
                        Write-Host ""
                        return $num
                    }
                }
            }
        }

        [Console]::SetCursorPosition(0, $startTop)
        Draw-Menu -Current $selected -Items $Options
    }
}

# ---------------------------------------------------------------------------
# 3. Uninstall Detection & Helper
# ---------------------------------------------------------------------------
function Find-OpenAvxUninstallEntry {
    $regPaths = @(
        'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
        'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*',
        'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*'
    )
    return Get-ItemProperty $regPaths -ErrorAction SilentlyContinue |
        Where-Object { $_.DisplayName -like '*OpenAVX*' -and $_.UninstallString } |
        Select-Object -First 1
}

function Find-OpenAvxManifest {
    $prefixes = @()
    if ($CustomPrefix) { $prefixes += $CustomPrefix }
    $prefixes += (Join-Path $env:LOCALAPPDATA 'Programs\OpenAVX')
    foreach ($p in $prefixes) {
        if (-not $p) { continue }
        $m = Join-Path $p 'share\openavx\install-manifest.txt'
        if (Test-Path $m) { return $m }
    }
    return $null
}

function Test-OpenAvxInstalled {
    if (Find-OpenAvxUninstallEntry) { return $true }
    if (Find-OpenAvxManifest) { return $true }
    if (Get-Command openavx -ErrorAction SilentlyContinue) { return $true }
    return $false
}

function Remove-OpenAvxFromPath {
    param([string]$BinDir)
    if (-not $BinDir) { return }
    foreach ($scope in @('User', 'Machine')) {
        try {
            $current = [Environment]::GetEnvironmentVariable('Path', $scope)
            if (-not $current) { continue }
            $filtered = ($current -split ';') | Where-Object { $_ -and ($_.TrimEnd('\') -ne $BinDir.TrimEnd('\')) }
            $updated = $filtered -join ';'
            if ($updated -ne $current) {
                [Environment]::SetEnvironmentVariable('Path', $updated, $scope)
            }
        } catch {
        }
    }
}

function Refresh-SessionPath {
    $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $parts = @($machinePath, $userPath) | Where-Object { $_ }
    if ($parts.Count -gt 0) {
        $env:Path = ($parts -join ';')
    }
}

function Uninstall-OpenAvx {
    $removed = $false
    $entry = Find-OpenAvxUninstallEntry
    if ($entry) {
        $uninst = $entry.UninstallString.Trim('"')
        if (Test-Path $uninst) {
            Write-Host "==> Running OpenAVX uninstaller..."
            $proc = Start-Process -FilePath $uninst -ArgumentList '/S' -Wait -PassThru
            if ($proc.ExitCode -ne 0) {
                throw "Uninstaller exited with code $($proc.ExitCode)."
            }
            $instDir = Split-Path $uninst -Parent
            Remove-OpenAvxFromPath -BinDir (Join-Path $instDir 'bin')
            $removed = $true
        }
    }

    $manifest = Find-OpenAvxManifest
    if ($manifest -and (Test-Path $manifest)) {
        Write-Host "==> Removing files listed in $manifest..."
        $manifestDir = Split-Path $manifest -Parent
        $prefixDir = Split-Path (Split-Path $manifestDir -Parent) -Parent
        foreach ($line in Get-Content -Path $manifest) {
            if ($line -and (Test-Path $line)) {
                Remove-Item -Path $line -Force -ErrorAction SilentlyContinue
            }
        }
        Remove-Item -Path $manifest -Force -ErrorAction SilentlyContinue
        Remove-OpenAvxFromPath -BinDir (Join-Path $prefixDir 'bin')
        $removed = $true
    }

    Refresh-SessionPath
    if ($removed) {
        Write-Host "==> OpenAVX uninstalled."
    } else {
        Write-Host "==> OpenAVX does not appear to be installed."
    }
}

function Resolve-OpenAvxVersion {
    param([string]$Requested)

    if (-not $Requested) {
        if ($Channel) {
            try {
                $releases = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases?per_page=30"
                $chanRel = $releases | Where-Object { -not $_.draft -and ($_.tag_name -match "-$Channel([.-]|$)") } | Select-Object -First 1
                if ($chanRel -and $chanRel.tag_name) {
                    $Requested = $chanRel.tag_name
                }
            } catch {
            }
            if (-not $Requested) {
                $html = (Invoke-WebRequest -Uri "https://github.com/$Repo/releases" -UseBasicParsing).Content
                if ($html -match "/$Repo/releases/tag/(v[0-9]+\.[0-9]+\.[0-9]+-$Channel[^""' <]*)") {
                    $Requested = $Matches[1]
                }
            }
            if (-not $Requested) {
                throw "No $Channel release found on GitHub."
            }
        } else {
            $resp = Invoke-WebRequest -Uri "https://github.com/$Repo/releases/latest" -MaximumRedirection 0 -UseBasicParsing -ErrorAction SilentlyContinue
            if ($resp -and $resp.Headers['Location']) {
                $Requested = ($resp.Headers['Location'] -split '/')[-1]
            } else {
                $releaseInfo = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest"
                $Requested = $releaseInfo.tag_name
            }
        }
    }

    if (-not $Requested -or $Requested -eq 'latest') {
        throw "Failed to resolve latest release tag from GitHub."
    }

    if ($Requested.StartsWith('v')) {
        return @{ Tag = $Requested; Number = $Requested.Substring(1) }
    }
    return @{ Tag = "v$Requested"; Number = $Requested }
}

# ---------------------------------------------------------------------------
# 4. Present Detected Platform & Interactive Arrow Selection
# ---------------------------------------------------------------------------
Write-Host "==> OpenAVX Installer (detected: windows/$Arch)"

if ($UninstallFlag) {
    Uninstall-OpenAvx
    exit 0
}

$ver = Resolve-OpenAvxVersion -Requested $Version
Write-Host "==> Target release: $($ver.Tag)"

$InstalledNow = Test-OpenAvxInstalled
$Action = ''
if ($HasPrebuilt) {
    if ($InstalledNow) {
        $choice = Select-Menu -DefaultIndex 1 -Options @(
            'Install / Update OpenAVX (Recommended)',
            'Install OpenAVX (GUI installer)',
            'Uninstall OpenAVX',
            'Cancel'
        )
        switch ($choice) {
            1 { $Action = 'nsis-silent' }
            2 { $Action = 'nsis-gui' }
            3 { Uninstall-OpenAvx; exit 0 }
            default {
                Write-Host "Cancelled."
                exit 0
            }
        }
    } else {
        $choice = Select-Menu -DefaultIndex 1 -Options @(
            'Install OpenAVX (Recommended)',
            'Install OpenAVX (GUI installer)',
            'Cancel'
        )
        switch ($choice) {
            1 { $Action = 'nsis-silent' }
            2 { $Action = 'nsis-gui' }
            default {
                Write-Host "Cancelled."
                exit 0
            }
        }
    }
} else {
    Write-Host "==> No prebuilt binary for windows/$Arch; installing from source."
    if ($InstalledNow) {
        $choice = Select-Menu -DefaultIndex 1 -Options @(
            'Install OpenAVX from source (CMake)',
            'Uninstall OpenAVX',
            'Cancel'
        )
        switch ($choice) {
            1 { $Action = 'source-cmake' }
            2 { Uninstall-OpenAvx; exit 0 }
            default {
                Write-Host "Cancelled."
                exit 0
            }
        }
    } else {
        $choice = Select-Menu -DefaultIndex 1 -Options @(
            'Install OpenAVX from source (CMake)',
            'Cancel'
        )
        switch ($choice) {
            1 { $Action = 'source-cmake' }
            default {
                Write-Host "Cancelled."
                exit 0
            }
        }
    }
}

# ---------------------------------------------------------------------------
# 4. Version Resolution & Checksum Verification Helpers
# ---------------------------------------------------------------------------
function Resolve-AssetFromSums {
    param(
        [string]$SumsPath,
        [string]$Pattern,
        [string]$FallbackName
    )

    foreach ($line in Get-Content -Path $SumsPath) {
        if ($line -match '^\s*[0-9a-fA-F]{64}\s+(\./)?(.+?)\s*$') {
            $name = $Matches[2]
            if ($name -match $Pattern) {
                return $name
            }
        }
    }
    return $FallbackName
}

function Test-Sha256Checksum {
    param(
        [string]$FilePath,
        [string]$AssetName,
        [string]$SumsPath
    )

    $expected = $null
    foreach ($line in Get-Content -Path $SumsPath) {
        if ($line -match '^\s*([0-9a-fA-F]{64})\s+(\./)?(.+?)\s*$') {
            if ($Matches[3] -eq $AssetName) {
                $expected = $Matches[1].ToLowerInvariant()
                break
            }
        }
    }

    if (-not $expected) {
        throw "Checksum entry for $AssetName not found in SHA256SUMS."
    }

    $actual = (Get-FileHash -Path $FilePath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $expected) {
        throw "SHA-256 mismatch for $AssetName`n  expected: $expected`n  actual:   $actual"
    }
}

function Ensure-OpenAvxOnPath {
    param([string]$PreferredPrefix)

    $candidates = @()
    if ($PreferredPrefix) {
        $candidates += (Join-Path $PreferredPrefix 'bin')
    }
    $candidates += 'C:\Program Files\OpenAVX\bin'
    $versioned = Get-ChildItem 'C:\Program Files' -Directory -Filter 'openavx*' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending |
        ForEach-Object { Join-Path $_.FullName 'bin' }
    if ($versioned) {
        $candidates += $versioned
    }

    $binDir = $candidates | Where-Object { $_ -and (Test-Path (Join-Path $_ 'openavx.exe')) } | Select-Object -First 1
    if (-not $binDir) {
        return
    }

    $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $allEntries = @()
    if ($machinePath) { $allEntries += ($machinePath -split ';') }
    if ($userPath) { $allEntries += ($userPath -split ';') }

    if ($allEntries -notcontains $binDir) {
        $isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
        $target = if ($isAdmin) { 'Machine' } else { 'User' }
        $current = [Environment]::GetEnvironmentVariable('Path', $target)
        $updated = if ([string]::IsNullOrWhiteSpace($current)) { $binDir } else { "$($current.TrimEnd(';'));$binDir" }
        [Environment]::SetEnvironmentVariable('Path', $updated, $target)
    }

    Refresh-SessionPath
}

# ---------------------------------------------------------------------------
# 5. Execute Selected Installation Method
# ---------------------------------------------------------------------------
$TmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("openavx-" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $TmpDir -Force | Out-Null

try {
    $Tag = $ver.Tag
    $VerNum = $ver.Number
    $BaseUrl = "https://github.com/$Repo/releases/download/$Tag"

    if ($Action -eq 'nsis-silent' -or $Action -eq 'nsis-gui') {
        $SumsPath = Join-Path $TmpDir 'SHA256SUMS'
        Invoke-WebRequest -Uri "$BaseUrl/SHA256SUMS" -OutFile $SumsPath -UseBasicParsing
        $Asset = Resolve-AssetFromSums -SumsPath $SumsPath -Pattern ("^openavx-.*-windows-" + [regex]::Escape($Arch) + "\.exe$") -FallbackName "openavx-$VerNum-windows-$Arch.exe"
        $InstallerPath = Join-Path $TmpDir $Asset

        Write-Host "==> Downloading OpenAVX $Tag ($Asset, $Action)..."
        Invoke-WebRequest -Uri "$BaseUrl/$Asset" -OutFile $InstallerPath -UseBasicParsing
        Test-Sha256Checksum -FilePath $InstallerPath -AssetName $Asset -SumsPath $SumsPath
        Write-Host "==> Verified SHA-256 checksum for $Asset"

        if ($Action -eq 'nsis-silent') {
            # NSIS requires /D= to be last and unquoted even when the path contains spaces.
            $argString = if ($CustomPrefix) { "/S /D=$CustomPrefix" } else { '/S' }
            Write-Host "==> Running silent installer..."
            $proc = Start-Process -FilePath $InstallerPath -ArgumentList $argString -Wait -PassThru
        } else {
            Write-Host "==> Launching GUI installer..."
            $proc = if ($CustomPrefix) {
                Start-Process -FilePath $InstallerPath -ArgumentList "/D=$CustomPrefix" -Wait -PassThru
            } else {
                Start-Process -FilePath $InstallerPath -Wait -PassThru
            }
        }

        if ($proc.ExitCode -ne 0) {
            throw "Installer exited with code $($proc.ExitCode)."
        }

        Ensure-OpenAvxOnPath -PreferredPrefix $CustomPrefix
    } elseif ($Action -eq 'source-cmake') {
        if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
            throw "CMake is required to build from source on windows/$Arch. Install CMake and a C compiler, then re-run."
        }

        $InstallPrefix = if ($CustomPrefix) {
            $CustomPrefix
        } else {
            Join-Path $env:LOCALAPPDATA 'Programs\OpenAVX'
        }

        $SrcZip = Join-Path $TmpDir 'src.zip'
        $SrcDir = Join-Path $TmpDir 'src'
        Write-Host "==> Downloading OpenAVX $Tag source..."
        Invoke-WebRequest -Uri "https://github.com/$Repo/archive/refs/tags/$Tag.zip" -OutFile $SrcZip -UseBasicParsing
        Expand-Archive -Path $SrcZip -DestinationPath $SrcDir -Force

        $ExtractedRoot = (Get-ChildItem -Path $SrcDir -Directory | Select-Object -First 1).FullName
        $BuildDir = Join-Path $ExtractedRoot 'build'

        Write-Host "==> Building OpenAVX $Tag with CMake..."
        & cmake -B $BuildDir -S $ExtractedRoot `
            -DCMAKE_BUILD_TYPE=Release `
            -DCMAKE_C_EXTENSIONS=OFF `
            -DBUILD_TESTING=OFF `
            "-DCMAKE_INSTALL_PREFIX=$InstallPrefix"
        if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

        & cmake --build $BuildDir --config Release -j $env:NUMBER_OF_PROCESSORS
        if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

        & cmake --install $BuildDir --config Release
        if ($LASTEXITCODE -ne 0) { throw "CMake install failed." }

        $cmakeManifest = Join-Path $BuildDir 'install_manifest.txt'
        if (Test-Path $cmakeManifest) {
            $manifestDir = Join-Path $InstallPrefix 'share\openavx'
            New-Item -ItemType Directory -Path $manifestDir -Force | Out-Null
            Copy-Item -Path $cmakeManifest -Destination (Join-Path $manifestDir 'install-manifest.txt') -Force
        }

        $BinDir = Join-Path $InstallPrefix 'bin'
        $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
        if ($userPath -notlike "*$BinDir*") {
            Write-Host "==> Note: add $BinDir to your PATH to run 'openavx' directly."
        }
    }

    Write-Host "==> OpenAVX $Tag installed."
    $openavxCmd = Get-Command openavx -ErrorAction SilentlyContinue
    if ($openavxCmd) {
        & $openavxCmd.Source --version
    } elseif ($CustomPrefix -and (Test-Path (Join-Path $CustomPrefix 'bin\openavx.exe'))) {
        & (Join-Path $CustomPrefix 'bin\openavx.exe') --version
    }
} finally {
    if (Test-Path $TmpDir) {
        Remove-Item -Path $TmpDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
