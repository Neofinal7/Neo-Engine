param(
    [string]$Preset = 'vs2026-dev',
    [string]$Configuration = 'RelWithDebInfo',
    [string]$Target = 'NeoEngine',
    [switch]$UnityBuild,
    [switch]$ForceConfigure
)

$ErrorActionPreference = 'Stop'

function Get-CmakePath {
    $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }

    $candidates = @(
        'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\18\Preview\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\18\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\18\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\17\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\17\Preview\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\17\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe',
        'C:\Program Files\Microsoft Visual Studio\17\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    )

    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) {
            return $candidate
        }
    }

    throw "cmake.exe was not found on PATH or in a known Visual Studio install location."
}

function Invoke-Checked {
    param(
        [string]$FilePath,
        [string[]]$Arguments,
        [string]$FailureMessage
    )

    $previousErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $FilePath @Arguments
    $exitCode = $LASTEXITCODE
    $ErrorActionPreference = $previousErrorActionPreference

    if ($exitCode -ne 0) {
        throw $FailureMessage
    }
}

function Assert-MaterialXReady {
    param([string]$RepoRoot)

    $materialXCMake = Join-Path $RepoRoot 'third_party\MaterialX\CMakeLists.txt'
    if (-not (Test-Path -LiteralPath $materialXCMake)) {
        throw @"
MaterialX is missing from third_party\MaterialX.

MaterialX is vendored with Neo Engine, so this checkout is incomplete. Re-clone the repository or restore third_party\MaterialX before building.
"@
    }
}

function Test-ConfigureNeeded {
    param(
        [string]$RepoRoot,
        [string]$BuildDir,
        [bool]$DesiredUnityBuild,
        [switch]$Force
    )

    if ($Force) {
        return $true
    }

    $cacheFile = Join-Path $BuildDir 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cacheFile)) {
        return $true
    }

    $cacheUnityBuild = Select-String -Path $cacheFile -Pattern '^NEO_UNITY_BUILD:BOOL=(.*)$' -ErrorAction SilentlyContinue
    if ($cacheUnityBuild) {
        $cachedEnabled = $cacheUnityBuild.Matches[0].Groups[1].Value -match '^(ON|TRUE|1)$'
        if ($cachedEnabled -ne $DesiredUnityBuild) {
            return $true
        }
    } elseif ($DesiredUnityBuild) {
        return $true
    }

    $stampFile = Join-Path $BuildDir 'CMakeFiles\generate.stamp'
    $configureTime = if (Test-Path -LiteralPath $stampFile) {
        (Get-Item -LiteralPath $stampFile).LastWriteTimeUtc
    } else {
        (Get-Item -LiteralPath $cacheFile).LastWriteTimeUtc
    }
    $configureInputs = @(
        'CMakeLists.txt',
        'CMakePresets.json',
        'build.ps1'
    )

    foreach ($relativePath in $configureInputs) {
        $inputPath = Join-Path $RepoRoot $relativePath
        if ((Test-Path -LiteralPath $inputPath) -and (Get-Item -LiteralPath $inputPath).LastWriteTimeUtc -gt $configureTime) {
            return $true
        }
    }

    return $false
}

$repoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $repoRoot "build\$Preset"
$cmake = Get-CmakePath

Write-Host "Using cmake: $cmake"
Write-Host "Preset: $Preset"
Write-Host "Target: $Target"
Write-Host "Unity build: $($UnityBuild.IsPresent)"

Assert-MaterialXReady -RepoRoot $repoRoot

$unityBuildValue = if ($UnityBuild.IsPresent) { 'ON' } else { 'OFF' }

if (Test-ConfigureNeeded -RepoRoot $repoRoot -BuildDir $buildDir -DesiredUnityBuild:$UnityBuild.IsPresent -Force:$ForceConfigure) {
    Invoke-Checked `
        -FilePath $cmake `
        -Arguments @('--preset', $Preset, "-DNEO_UNITY_BUILD=$unityBuildValue") `
        -FailureMessage "CMake generation failed for preset '$Preset'."
} else {
    Write-Host "Configure: up to date"
}

Invoke-Checked `
    -FilePath $cmake `
    -Arguments @('--build', $buildDir, '--config', $Configuration, '--target', $Target) `
    -FailureMessage "CMake build failed for target '$Target' ($Configuration)."
