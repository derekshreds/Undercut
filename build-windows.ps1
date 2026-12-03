<#
.SYNOPSIS
    Undercut - signed Windows release zips for x64 and ARM64.

.DESCRIPTION
    Installs anything missing with winget (Git, CMake, and Visual Studio 2022 Build Tools with the x64 and
    ARM64 C++ tools), then builds, tests, stages, signs and zips each architecture.

    Every .exe and plug-in is Authenticode-signed. The certificate comes from, in order:
      1. signing\undercut-signing.pfx, with its password in signing\password.txt (the Snacks layout)
      2. a code-signing certificate for "CN=Derek Morris" in your certificate store (Cert:\CurrentUser\My)
      3. a new self-signed "CN=Derek Morris" certificate, created in that store and valid for five years
    Self-signed signatures name the publisher, but other PCs do not trust them automatically.

    Output: out\release\<version>\Undercut-<version>-Windows-<arch>.zip and SHA256SUMS-Windows.txt

.PARAMETER Arch
    x64, ARM64 or all (default). This PC's own architecture builds first and is the only one tested.
.PARAMETER SkipTests
    Skip the test suites.
.PARAMETER NoSign
    Leave the binaries unsigned.
.PARAMETER NoInstall
    Stop instead of installing missing tools.
.PARAMETER Publisher
    Certificate subject for the self-signed certificate (default: Derek Morris).
.PARAMETER Asio
    Build with ASIO driver support. Read the ASIO entry in THIRD-PARTY-NOTICES.md first.
.PARAMETER Linux
    Also build the Linux x64 tarball in Docker Desktop (installed with winget if missing).
.PARAMETER LinuxOnly
    Build only the Linux x64 tarball.

.EXAMPLE
    .\build-windows.bat
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\build-windows.ps1 -Arch x64 -SkipTests
.EXAMPLE
    .\build-windows.bat -Linux
#>
[CmdletBinding()]
param(
    [ValidateSet('x64', 'ARM64', 'all')][string]$Arch = 'all',
    [switch]$SkipTests,
    [switch]$NoSign,
    [switch]$NoInstall,
    [string]$Publisher = 'Derek Morris',
    [switch]$Asio,
    [switch]$Linux,
    [switch]$LinuxOnly
)

Set-StrictMode -Version 3
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Root = $PSScriptRoot
Set-Location $Root
$TimestampUrl = 'http://timestamp.digicert.com'

function Write-Step([string]$Text) { Write-Host ''; Write-Host "== $Text" -ForegroundColor Cyan }
function Stop-Build([string]$Text) { Write-Host "ERROR: $Text" -ForegroundColor Red; exit 1 }
function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { Stop-Build "$(Split-Path -Leaf $Exe) failed with exit code $LASTEXITCODE" }
}
function Update-SessionPath {
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
}
function Add-ToPathIfPresent([string]$Folder) {
    if ((Test-Path $Folder) -and -not (($env:Path -split ';') -contains $Folder)) { $env:Path = "$Folder;$env:Path" }
}

if ([Environment]::OSVersion.Platform -ne 'Win32NT') { Stop-Build 'Run this script on Windows.' }

$cmakeLists = Get-Content (Join-Path $Root 'CMakeLists.txt') -Raw
if ($cmakeLists -notmatch 'project\(Undercut VERSION ([0-9][0-9.]*)') { Stop-Build 'Could not read the version from CMakeLists.txt.' }
$Version = $Matches[1]
$HostArch = 'x64'
$osArch = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
if ($osArch -eq 'Arm64' -or [Environment]::GetEnvironmentVariable('PROCESSOR_ARCHITECTURE') -eq 'ARM64') { $HostArch = 'ARM64' }
if ($LinuxOnly) {
    $Arches = @()
    $Linux = $true
} elseif ($Arch -eq 'all') {
    $Arches = @($HostArch) + @(@('x64', 'ARM64') | Where-Object { $_ -ne $HostArch })
} else {
    $Arches = @($Arch)
}
$Targets = @($Arches | ForEach-Object { "Windows $_" })
if ($Linux) { $Targets += 'Linux x64' }

Write-Host ''
Write-Host '  ================================================' -ForegroundColor Cyan
Write-Host "   Undercut $Version - release ($($Targets -join ', '))" -ForegroundColor Cyan
Write-Host '  ================================================' -ForegroundColor Cyan
if ($Root.Length -gt 60) {
    Write-Warning "The repository path is long ($Root). If the build fails on path length, move it somewhere short such as C:\src\Undercut."
}

# ---------------------------------------------------------------------------
# Tools
# ---------------------------------------------------------------------------
function Install-WithWinget([string]$Id, [string[]]$Extra = @()) {
    if ($NoInstall) { Stop-Build "$Id is missing. Install it, or run without -NoInstall." }
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Stop-Build "winget is not available. Install 'App Installer' from the Microsoft Store, then run this again."
    }
    Write-Host "Installing $Id with winget (Windows may ask for permission)..."
    & winget install --id $Id --exact --source winget --accept-package-agreements --accept-source-agreements @Extra
    Update-SessionPath
}

function Get-CMakeVersion {
    $cmake = Get-Command cmake -ErrorAction SilentlyContinue
    if (-not $cmake) { return $null }
    $line = (& cmake --version | Select-Object -First 1)
    if ($line -match '(\d+\.\d+(\.\d+)?)') { return [version]$Matches[1] }
    return $null
}

$BuildWindows = $Arches.Count -gt 0
if ($BuildWindows) {
Write-Step 'Checking build tools'
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    Install-WithWinget 'Git.Git'
    Add-ToPathIfPresent "$env:ProgramFiles\Git\cmd"
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Stop-Build 'Git is still not available. Open a new terminal and run this again.' }
}
Write-Host "Git: $((& git --version) -replace 'git version ', '')"

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$components = @()
if ($Arches -contains 'x64') { $components += 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' }
if ($Arches -contains 'ARM64') { $components += 'Microsoft.VisualStudio.Component.VC.Tools.ARM64' }

function Find-VisualStudio {
    if (-not (Test-Path $vswhere)) { return $null }
    $found = & $vswhere -products * -latest -requires @components -format json | ConvertFrom-Json
    if (-not $found) { return $null }
    return @($found)[0]
}

$vs = Find-VisualStudio
if (-not $vs) {
    $existing = $null
    if (Test-Path $vswhere) { $existing = @(& $vswhere -products * -latest -format json | ConvertFrom-Json) | Select-Object -First 1 }
    if ($existing) {
        if ($NoInstall) { Stop-Build "Visual Studio at $($existing.installationPath) lacks: $($components -join ', ')" }
        Write-Host "Adding the C++ build tools to Visual Studio at $($existing.installationPath)..."
        $setup = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\setup.exe'
        # Build Tools calls the C++ workload VCTools; Community, Professional and Enterprise call it NativeDesktop.
        $workload = 'Microsoft.VisualStudio.Workload.NativeDesktop'
        if ($existing.productId -eq 'Microsoft.VisualStudio.Product.BuildTools') { $workload = 'Microsoft.VisualStudio.Workload.VCTools' }
        # The installed setup.exe rejects --wait (exit code 87); only the vs_*.exe bootstrappers accept it.
        # Start it elevated so -Wait follows the process that does the install.
        $modify = @('modify', '--installPath', "`"$($existing.installationPath)`"", '--add', $workload, '--includeRecommended', '--passive', '--norestart')
        foreach ($c in $components) { $modify += @('--add', $c) }
        $process = Start-Process -FilePath $setup -ArgumentList $modify -Verb RunAs -Wait -PassThru
        if ($process.ExitCode -ne 0 -and $process.ExitCode -ne 3010) { Stop-Build "The Visual Studio installer exited with code $($process.ExitCode)." }
    } else {
        $override = '--wait --passive --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
        foreach ($c in $components) { $override += " --add $c" }
        Install-WithWinget 'Microsoft.VisualStudio.2022.BuildTools' @('--override', $override)
    }
    $vs = Find-VisualStudio
    if (-not $vs) { Stop-Build "Visual Studio C++ build tools are still missing ($($components -join ', ')). A restart may be needed; then run this again." }
}
$vsMajor = ([version]$vs.installationVersion).Major
if ($vsMajor -ge 18) { $Generator = 'Visual Studio 18 2026'; $minimumCMake = [version]'4.2' }
else { $Generator = 'Visual Studio 17 2022'; $minimumCMake = [version]'3.22' }
Write-Host "Visual Studio: $($vs.displayName) $($vs.installationVersion)"

$cmakeVersion = Get-CMakeVersion
if (-not $cmakeVersion -or $cmakeVersion -lt $minimumCMake) {
    if ($cmakeVersion) { Write-Host "CMake $cmakeVersion is older than $minimumCMake." }
    Install-WithWinget 'Kitware.CMake'
    Add-ToPathIfPresent "$env:ProgramFiles\CMake\bin"
    $cmakeVersion = Get-CMakeVersion
    if (-not $cmakeVersion -or $cmakeVersion -lt $minimumCMake) { Stop-Build "CMake $minimumCMake or newer is required. Open a new terminal and run this again." }
}
Write-Host "CMake: $cmakeVersion"
}

# ---------------------------------------------------------------------------
# Signing certificate
# ---------------------------------------------------------------------------
$SignTool = $null
$SignArgs = @()
$Certificate = $null
if ($BuildWindows -and -not $NoSign) {
    Write-Step 'Preparing code signing'
    $kitsBin = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    $toolFolders = @('x64')
    if ($HostArch -eq 'ARM64') { $toolFolders = @('arm64', 'x64') }
    foreach ($folder in $toolFolders) {
        if ($SignTool) { break }
        $SignTool = Get-ChildItem $kitsBin -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
            Where-Object { $_.Directory.Name -eq $folder } |
            Sort-Object { try { [version]$_.Directory.Parent.Name } catch { [version]'0.0' } } -Descending |
            Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $SignTool) { Stop-Build 'signtool.exe was not found. Install the Windows SDK, or run with -NoSign.' }

    $pfx = Join-Path $Root 'signing\undercut-signing.pfx'
    $passwordFile = Join-Path $Root 'signing\password.txt'
    if (Test-Path $pfx) {
        if (-not (Test-Path $passwordFile)) { Stop-Build 'signing\password.txt is missing. It holds the password for signing\undercut-signing.pfx.' }
        $SignArgs = @('/f', $pfx, '/p', (Get-Content $passwordFile -Raw).Trim())
        Write-Host 'Certificate: signing\undercut-signing.pfx'
    } else {
        $Certificate = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
            Where-Object { $_.Subject -eq "CN=$Publisher" -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(7) } |
            Sort-Object NotAfter -Descending | Select-Object -First 1
        if ($Certificate) {
            Write-Host "Certificate: CN=$Publisher from your certificate store, valid until $($Certificate.NotAfter.ToString('yyyy-MM-dd'))"
        } else {
            Write-Host "Creating a self-signed code-signing certificate for CN=$Publisher (valid for five years)..."
            $Certificate = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=$Publisher" `
                -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(5) `
                -FriendlyName 'Undercut Code Signing' -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256
        }
        $SignArgs = @('/sha1', $Certificate.Thumbprint, '/s', 'My')
        Write-Host "Thumbprint: $($Certificate.Thumbprint)"
    }
}

function Set-Signatures([string]$Folder) {
    if (-not $SignTool) { return }
    $files = @(Get-ChildItem $Folder -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll', '.vst3' } | Select-Object -ExpandProperty FullName)
    if ($files.Count -eq 0) { Stop-Build "Nothing to sign in $Folder." }
    & $SignTool sign /fd SHA256 /tr $TimestampUrl /td SHA256 @SignArgs /q @files
    if ($LASTEXITCODE -ne 0) {
        Write-Warning 'Signing with a timestamp failed (no internet connection?). Signing without a timestamp.'
        & $SignTool sign /fd SHA256 @SignArgs /q @files
        if ($LASTEXITCODE -ne 0) { Stop-Build 'signtool could not sign the release.' }
    }
    foreach ($file in $files) {
        if (-not (Get-AuthenticodeSignature $file).SignerCertificate) { Stop-Build "$file has no signature." }
    }
    Write-Host "Signed $($files.Count) files."
}

# ---------------------------------------------------------------------------
# Build each architecture
# ---------------------------------------------------------------------------
$Out = Join-Path $Root "out\release\$Version"
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$PresetCache = Join-Path $Out 'work-windows-presets'
Remove-Item -Recurse -Force $PresetCache -ErrorAction SilentlyContinue
$JuceDir = Join-Path $Root 'build\deps\JUCE'
$Zips = @()

foreach ($a in $Arches) {
    $native = ($a -eq $HostArch)
    $build = Join-Path $Root "build\win-$a"
    $work = Join-Path $Out "work-windows-$a"
    $stage = Join-Path $work 'Undercut'

    Write-Step "Building Undercut $Version for Windows $a"
    $configure = @('-S', $Root, '-B', $build, '-G', $Generator, '-A', $a)
    if ($Asio) { $configure += '-DUNDERCUT_ENABLE_ASIO=ON' } else { $configure += '-DUNDERCUT_ENABLE_ASIO=OFF' }
    if (Test-Path (Join-Path $JuceDir 'CMakeLists.txt')) { $configure += "-DJUCE_SOURCE_DIR=$JuceDir" }
    Invoke-Tool cmake $configure
    Invoke-Tool cmake @('--build', $build, '--config', 'Release', '--parallel', '--target', 'Undercut', 'StudioPluginSuite', 'TideRender', 'UndercutUnpack')

    if ($SkipTests) {
        Write-Host 'Tests skipped (-SkipTests).'
    } elseif ($native) {
        Write-Step "Testing $a"
        Invoke-Tool ctest @('--test-dir', $build, '-C', 'Release', '--output-on-failure')
    } else {
        Write-Host "Tests skipped: $a binaries cannot run on this $HostArch PC."
    }

    Write-Step "Staging $a"
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    Invoke-Tool cmake @('--install', $build, '--config', 'Release', '--prefix', $stage)
    if ($native -and -not (Test-Path $PresetCache)) {
        $export = Start-Process -FilePath (Join-Path $stage 'Undercut.exe') -ArgumentList @('--export-factory-presets', "`"$PresetCache`"") -Wait -PassThru -NoNewWindow
        if ($export.ExitCode -ne 0) { Stop-Build "Exporting the factory presets failed with exit code $($export.ExitCode)." }
    }
    if (Test-Path $PresetCache) {
        Copy-Item -Recurse $PresetCache (Join-Path $stage 'Factory presets')
    } else {
        Write-Warning "No factory presets for $($a): build this PC's own architecture first to export them."
    }

    if ($SignTool) { Write-Step "Signing $a"; Set-Signatures $stage }

    $zip = Join-Path $Out "Undercut-$Version-Windows-$a.zip"
    Remove-Item -Force $zip -ErrorAction SilentlyContinue
    Compress-Archive -Path $stage -DestinationPath $zip
    Remove-Item -Recurse -Force $work
    $Zips += $zip
    Write-Host "Created $zip"
}
Remove-Item -Recurse -Force $PresetCache -ErrorAction SilentlyContinue

if ($Linux) {
    Write-Step "Building Undercut $Version for Linux x64 in Docker"
    if (-not (Get-Command docker -ErrorAction SilentlyContinue)) {
        Install-WithWinget 'Docker.DockerDesktop'
        Stop-Build 'Docker Desktop is installed. Start it once (Windows may need a restart first), then run this again.'
    }
    # docker info prints warnings on stderr even when Docker is running, and Windows PowerShell turns redirected
    # native stderr into a terminating error under 'Stop', so let cmd discard the output.
    & cmd /c 'docker info >nul 2>&1'
    if ($LASTEXITCODE -ne 0) { Stop-Build 'Start Docker Desktop, wait until it is running, then run this again.' }
    $image = 'undercut-linux-builder:x64'
    Invoke-Tool docker @('build', '-q', '--platform', 'linux/amd64', '-t', $image,
        '-f', (Join-Path $Root 'Scripts\release\linux-builder.Dockerfile'), (Join-Path $Root 'Scripts\release'))
    $tests = '1'
    if ($SkipTests) { $tests = '0' }
    # The build directory lives in a named Docker volume, so later runs rebuild incrementally.
    Invoke-Tool docker @('run', '--rm', '--platform', 'linux/amd64',
        '-v', "${Root}:/src:ro", '-v', 'undercut-linux-build-x64:/build', '-v', "${Out}:/out",
        $image, 'bash', '/src/Scripts/release/linux-build.sh', '/src', '/build', '/out', 'x64', $Version, $tests)
    $tarball = Join-Path $Out "Undercut-$Version-Linux-x64.tar.gz"
    if (-not (Test-Path $tarball)) { Stop-Build "The Linux build did not produce $tarball." }
    $line = "{0}  {1}" -f (Get-FileHash $tarball -Algorithm SHA256).Hash.ToLower(), (Split-Path -Leaf $tarball)
    Set-Content -Path (Join-Path $Out 'SHA256SUMS-Linux-x64.txt') -Value $line -Encoding ascii
    Write-Host "Created $tarball"
}

if ($Certificate) {
    $cer = Join-Path $Out 'Undercut-signing-certificate.cer'
    Export-Certificate -Cert $Certificate -FilePath $cer -Force | Out-Null
    Write-Host "Public certificate: $cer"
}
if ($Zips.Count -gt 0) {
    $sums = foreach ($zip in $Zips) { "{0}  {1}" -f (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower(), (Split-Path -Leaf $zip) }
    Set-Content -Path (Join-Path $Out 'SHA256SUMS-Windows.txt') -Value $sums -Encoding ascii
}
Write-Host ''
Write-Host "Done: $Out" -ForegroundColor Green
