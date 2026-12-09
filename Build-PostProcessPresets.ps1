param(
    [Parameter(Mandatory = $true)][string] $EngineRoot,
    [string] $ProjectFile,
    [string] $EditorTarget = 'UnrealEditor'
)

$ErrorActionPreference = 'Stop'
if (!$ProjectFile) {
    $projects = @(Get-ChildItem -LiteralPath $PSScriptRoot -File -Filter '*.uproject')
    if ($projects.Count -ne 1) {
        throw 'Provide -ProjectFile with the path to your existing .uproject.'
    }
    $ProjectFile = $projects[0].FullName
}
$project = (Resolve-Path -LiteralPath $ProjectFile).Path
$plugin = Join-Path (Split-Path $project -Parent) 'Plugins/PostProcessPresets/PostProcessPresets.uplugin'
if (!(Test-Path -LiteralPath $plugin -PathType Leaf)) {
    throw "Install the PostProcessPresets source under this project's Plugins directory first."
}
$build = (Resolve-Path -LiteralPath (Join-Path $EngineRoot 'Engine/Build/BatchFiles/Build.bat')).Path
& $build $EditorTarget Win64 Development "-Project=$project" "-Plugin=$plugin" -WaitMutex -NoHotReloadFromIDE
if ($LASTEXITCODE -ne 0) { throw "PostProcessPresets build failed (exit code $LASTEXITCODE)." }
Write-Output "Built PostProcessPresets in $(Split-Path $plugin -Parent)"
