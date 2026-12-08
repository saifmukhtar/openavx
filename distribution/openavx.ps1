#Requires -Version 5.1
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$Repo = 'saifmukhtar/openavx'
$Version = $env:OPENAVX_VERSION
$CustomPrefix = $env:OPENAVX_PREFIX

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
    $startTop = [Console]::CursorTop
    Draw-Menu -Current $selected -Items $Options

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
# 3. Present Detected Platform & Interactive Arrow Selection
# ---------------------------------------------------------------------------
Write-Host "==> OpenAVX Installer (detected: windows/$Arch)"

$Action = ''
if ($HasPrebuilt) {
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
} else {
    Write-Host "==> No prebuilt binary for windows/$Arch; installing from source."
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

# ---------------------------------------------------------------------------
# 4. Version Resolution & Checksum Verification Helpers
# ---------------------------------------------------------------------------
function Resolve-OpenAvxVersion {
    param([string]$Requested)

    if (-not $Requested) {
        $resp = Invoke-WebRequest -Uri "https://github.com/$Repo/releases/latest" -MaximumRedirection 0 -ErrorAction SilentlyContinue
        if ($resp -and $resp.Headers['Location']) {
            $Requested = ($resp.Headers['Location'] -split '/')[-1]
        } else {
            $releaseInfo = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest"
            $Requested = $releaseInfo.tag_name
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

function Refresh-SessionPath {
    $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $parts = @($machinePath, $userPath) | Where-Object { $_ }
    if ($parts.Count -gt 0) {
        $env:Path = ($parts -join ';')
    }
}

# ---------------------------------------------------------------------------
# 5. Execute Selected Installation Method
# ---------------------------------------------------------------------------
$TmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("openavx-" + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $TmpDir -Force | Out-Null

try {
    $ver = Resolve-OpenAvxVersion -Requested $Version
    $Tag = $ver.Tag
    $VerNum = $ver.Number
    $BaseUrl = "https://github.com/$Repo/releases/download/$Tag"

    if ($Action -eq 'nsis-silent' -or $Action -eq 'nsis-gui') {
        $Asset = "openavx-$VerNum-windows-$Arch.exe"
        $SumsPath = Join-Path $TmpDir 'SHA256SUMS'
        $InstallerPath = Join-Path $TmpDir $Asset

        Write-Host "==> Downloading OpenAVX $Tag (windows/$Arch, $Action)..."
        Invoke-WebRequest -Uri "$BaseUrl/SHA256SUMS" -OutFile $SumsPath -UseBasicParsing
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

        Refresh-SessionPath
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
