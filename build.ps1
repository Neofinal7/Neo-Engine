param(
    [string]$Preset = 'vs2026-release',
    [string]$Configuration = 'Release',
    [string]$Target = 'NeoEngine'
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

function Get-GitPath {
    $cmd = Get-Command git.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }

    throw "git.exe was not found on PATH. Git is required to initialize and patch submodules."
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

function Initialize-Submodules {
    param([string]$Git)

    Invoke-Checked `
        -FilePath $Git `
        -Arguments @('submodule', 'update', '--init', '--', 'third_party/MaterialX', 'src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor') `
        -FailureMessage 'Failed to initialize git submodules.'
}

function Apply-SubmodulePatches {
    param([string]$Git)

    $nodeEditorDir = Join-Path $repoRoot 'src\engine\rendering\MaterialX implementation\MaterialXGraphEditor\External\ImGuiNodeEditor'
    $patchFile = Join-Path $repoRoot 'patches\imgui-node-editor-imgui-compat.patch'

    if (-not (Test-Path $patchFile)) {
        return
    }

    if (-not (Test-Path (Join-Path $nodeEditorDir 'imgui_node_editor.cpp'))) {
        throw "ImGuiNodeEditor submodule is missing after initialization."
    }

    $previousErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $Git -C $nodeEditorDir apply --reverse --check $patchFile 2>$null
    $patchAlreadyApplied = $LASTEXITCODE -eq 0
    $ErrorActionPreference = $previousErrorActionPreference

    if ($patchAlreadyApplied) {
        return
    }

    Invoke-Checked `
        -FilePath $Git `
        -Arguments @('-C', $nodeEditorDir, 'apply', $patchFile) `
        -FailureMessage 'Failed to apply ImGuiNodeEditor compatibility patch.'
}

$repoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $repoRoot "build\$Preset"
$cmake = Get-CmakePath
$git = Get-GitPath

Write-Host "Using cmake: $cmake"
Write-Host "Preset: $Preset"
Write-Host "Target: $Target"

Initialize-Submodules -Git $git
Apply-SubmodulePatches -Git $git

Invoke-Checked `
    -FilePath $cmake `
    -Arguments @('--preset', $Preset) `
    -FailureMessage "CMake generation failed for preset '$Preset'."

Invoke-Checked `
    -FilePath $cmake `
    -Arguments @('--build', $buildDir, '--config', $Configuration, '--target', $Target) `
    -FailureMessage "CMake build failed for target '$Target' ($Configuration)."
