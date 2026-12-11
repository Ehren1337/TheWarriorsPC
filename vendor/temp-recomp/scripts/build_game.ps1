param(
    [string]$GamePath,
    [string]$Image,
    [switch]$CheckOnly,
    [switch]$NoInstall,
    [switch]$NoPrompt
)
$ErrorActionPreference = 'Stop'
$KitRoot = Split-Path $PSScriptRoot -Parent

function Invoke-Live([string]$Program, [string[]]$Arguments) {
    Write-Host ("`n> " + $Program + ' ' + ($Arguments -join ' ')) -ForegroundColor Cyan
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Command failed (exit $LASTEXITCODE): $Program" }
}

function Update-ToolPath {
    $paths = @($env:Path, [Environment]::GetEnvironmentVariable('Path', 'Machine'),
        [Environment]::GetEnvironmentVariable('Path', 'User'),
        "$env:ProgramFiles\LLVM\bin", "$env:ProgramFiles\CMake\bin", "$env:ProgramFiles\Ninja")
    $env:Path = ($paths | Where-Object { $_ }) -join ';'
}

function Read-ToolOutput([string]$Program, [string[]]$Arguments) {
    $previous = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        $text = & $Program @Arguments 2>&1
        if ($LASTEXITCODE -eq 0) { return ($text -join ' ') }
        return $null
    } finally { $ErrorActionPreference = $previous }
}

function Find-Python {
    $candidates = @()
    $launcher = Get-Command py.exe -ErrorAction SilentlyContinue
    if ($launcher) { $candidates += @{ Program=$launcher.Source; Prefix=@('-3') } }
    $python = Get-Command python.exe -ErrorAction SilentlyContinue
    if ($python -and $python.Source -notlike '*\WindowsApps\*') {
        $candidates += @{ Program=$python.Source; Prefix=@() }
    }
    foreach ($key in @('HKCU:\Software\Python\PythonCore', 'HKLM:\Software\Python\PythonCore')) {
        foreach ($version in @(Get-ChildItem $key -ErrorAction SilentlyContinue | Sort-Object PSChildName -Descending)) {
            $install = Get-Item ($version.PSPath + '\InstallPath') -ErrorAction SilentlyContinue
            if ($install) {
                $path = Join-Path ($install.GetValue('')) 'python.exe'
                if (Test-Path -LiteralPath $path) { $candidates += @{ Program=$path; Prefix=@() } }
            }
        }
    }
    foreach ($candidate in $candidates) {
        $program = $candidate.Program; $prefix = $candidate.Prefix
        $result = Read-ToolOutput $program (@($prefix) + @('-B','-c','import sys; assert sys.version_info >= (3,11) and sys.maxsize > 2**32; print(sys.version.split()[0])'))
        if ($result) { return @{ Program=$program; Prefix=$prefix; Version=([string]$result) } }
    }
    return $null
}

function Find-CxxEnvironment {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (!(Test-Path -LiteralPath $vswhere)) { return $false }
    $installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$installation) { return $false }
    $vcvars = Join-Path ([string]$installation) 'VC\Auxiliary\Build\vcvars64.bat'
    if (!(Test-Path -LiteralPath $vcvars)) { return $false }
    Write-Host "[check] Loading C++ tools: $installation"
    # Capture only to import the build environment, never print environment values.
    $env:TEMP_BUILD_VCVARS = $vcvars
    $lines = & $env:ComSpec /d /s /c 'call "%TEMP_BUILD_VCVARS%" >nul && set'
    Remove-Item Env:TEMP_BUILD_VCVARS -ErrorAction SilentlyContinue
    if ($LASTEXITCODE -ne 0) { return $false }
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
    }
    return ($env:WindowsSdkDir -and $env:WindowsSDKVersion -and
        (Test-Path -LiteralPath (Join-Path $env:WindowsSdkDir ("Include\" + $env:WindowsSDKVersion.TrimEnd('\') + '\um\Windows.h'))))
}

function Test-Tool([string]$Program, [version]$Minimum) {
    $command = Get-Command $Program -ErrorAction SilentlyContinue
    if (!$command) { return $false }
    $text = Read-ToolOutput $command.Source @('--version')
    if (!$text) { return $false }
    $match = [regex]::Match(($text -join ' '), '\d+\.\d+(?:\.\d+)?')
    if (!$match.Success -or [version]$match.Value -lt $Minimum) { return $false }
    Write-Host "[OK] $Program $($match.Value): $($command.Source)" -ForegroundColor Green
    return $true
}

function Get-Requirements {
    $missing = @()
    if (!(Find-CxxEnvironment)) {
        Write-Host '[missing] Visual Studio C++ tools and Windows SDK' -ForegroundColor Yellow
        $missing += @{ Name='Visual Studio C++ Build Tools + Windows SDK'; Id='Microsoft.VisualStudio.2022.BuildTools'; Extra=@('--force','--override','--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --norestart') }
    } else { Write-Host '[OK] Visual Studio C++ tools and Windows SDK' -ForegroundColor Green }
    $script:Python = Find-Python
    if (!$script:Python) {
        Write-Host '[missing] Python 3.11+ (64-bit)' -ForegroundColor Yellow
        $missing += @{ Name='Python 3.13 (64-bit)'; Id='Python.Python.3.13'; Extra=@() }
    } else { Write-Host "[OK] Python $($script:Python.Version): $($script:Python.Program)" -ForegroundColor Green }
    foreach ($tool in @(
        @{ Program='clang++'; Minimum=[version]'16.0'; Name='LLVM/Clang'; Id='LLVM.LLVM' },
        @{ Program='cmake'; Minimum=[version]'3.24'; Name='CMake'; Id='Kitware.CMake' },
        @{ Program='ninja'; Minimum=[version]'1.10'; Name='Ninja'; Id='Ninja-build.Ninja' }
    )) {
        if (!(Test-Tool $tool.Program $tool.Minimum)) {
            Write-Host "[missing] $($tool.Name) $($tool.Minimum)+" -ForegroundColor Yellow
            $missing += @{ Name=$tool.Name; Id=$tool.Id; Extra=@() }
        }
    }
    return $missing
}

# Dot-sourcing exposes the same real requirement/command functions to focused tests.
if ($MyInvocation.InvocationName -eq '.') { return }
try {
    Write-Host 'temp-recomp - Build a game' -ForegroundColor Cyan
    Write-Host 'Requirement checks and all build output appear live in this window.'
    Write-Host 'Use your own game. This kit contains no game files.'
    if (![Environment]::Is64BitOperatingSystem) { throw 'Windows x64 is required.' }
    Update-ToolPath
    $missing = @(Get-Requirements)
    if ($missing.Count) {
        if ($CheckOnly -or $NoInstall -or $NoPrompt) { throw 'Requirements missing. Run Build Game.bat interactively to install them.' }
        Write-Host "`nThese tools are missing:"
        foreach ($item in $missing) { Write-Host "  $($item.Name) [$($item.Id)]" }
        if ((Read-Host 'Install these tools with WinGet? [y/N]') -notmatch '^(y|yes)$') { throw 'Installation declined. Existing programs were not changed.' }
        $winget = Get-Command winget.exe -ErrorAction SilentlyContinue
        if (!$winget) { throw 'Install Microsoft App Installer (WinGet) from the Microsoft Store, then rerun this .bat.' }
        foreach ($item in $missing) {
            Invoke-Live $winget.Source (@('install','--id',$item.Id,'--exact','--source','winget',
                '--accept-source-agreements','--accept-package-agreements') + $item.Extra)
        }
        Update-ToolPath
        $missing = @(Get-Requirements)
        if ($missing.Count) { throw 'Some tools are still unavailable. Complete their installers or restart Windows if requested, then rerun this .bat.' }
    }
    if (!$GamePath) {
        if ($CheckOnly) { Write-Host "`nAll build requirements passed." -ForegroundColor Green; exit 0 }
        if ($NoPrompt) { throw 'Supply -GamePath with the game project folder.' }
        $GamePath = (Read-Host 'Game project folder (contains native and config)').Trim('"')
    }
    $GamePath = (Resolve-Path -LiteralPath $GamePath).Path
    # build_game.py takes a matching image from ISO\ itself.
    $isoFolderImage = Get-ChildItem -LiteralPath (Join-Path $GamePath 'ISO') -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -in '.iso', '.xiso' } | Select-Object -First 1
    if (!(Test-Path -LiteralPath (Join-Path $GamePath 'assets\retail\default.xbe')) -and !$Image -and !$isoFolderImage -and
        !$NoPrompt -and !$CheckOnly) {
        $Image = (Read-Host 'Path to your matching original Xbox ISO').Trim('"')
    }
    $arguments = @($script:Python.Prefix) + @('-B', (Join-Path $PSScriptRoot 'build_game.py'), $GamePath)
    if ($Image) { $arguments += @('--image', $Image) }
    if ($CheckOnly) { $arguments += '--check' }
    Invoke-Live $script:Python.Program $arguments
    exit 0
} catch {
    Write-Host "`nERROR: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
