<#
    Build Desiree with the installed Visual Studio C++ toolset.
    Only C++ project inputs are compiled; config.json and the OpenCode chat agent are copied next to each exe.
#>
param(
    [ValidateSet('Debug', 'Release', 'Both')]
    [string]$Configuration = 'Both'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Definition
$solution = Join-Path $root 'Desiree.sln'
$configPath = Join-Path $root 'config.json'
$agentPath = Join-Path $root 'agents\desiree-chat.md'
$opencodeConfigPath = Join-Path $root 'opencode.jsonc'
$assetsPath = Join-Path $root 'assets'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'vswhere.exe was not found. Install Visual Studio with the Desktop development with C++ workload.'
}
$installation = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($installation)) {
    throw 'No Visual Studio installation with the C++ x64 toolset was found.'
}
$vcvars = Join-Path $installation 'VC\Auxiliary\Build\vcvarsall.bat'
$msbuild = Join-Path $installation 'MSBuild\Current\Bin\MSBuild.exe'
if (-not (Test-Path -LiteralPath $vcvars) -or -not (Test-Path -LiteralPath $msbuild)) {
    throw 'MSBuild or vcvarsall.bat is missing from the Visual Studio installation.'
}

$configs = @()
if ($Configuration -eq 'Both') { $configs = @('Debug', 'Release') } else { $configs = @($Configuration) }

foreach ($config in $configs) {
    Write-Host "Building Desiree [$config|x64]..."
    $command = '"' + $vcvars + '" x64 && "' + $msbuild + '" "' + $solution + '" /p:Configuration=' + $config + ' /p:Platform=x64 /m /v:minimal'
    & cmd.exe /d /s /c $command
    if ($LASTEXITCODE -ne 0) { throw "Build failed for $config." }
    $outDir = Join-Path $root ('bin\x64\' + $config)
    Copy-Item -LiteralPath $configPath -Destination (Join-Path $outDir 'config.json') -Force
    if (Test-Path -LiteralPath $agentPath) {
        $agentOutDir = Join-Path $outDir '.opencode\agents'
        New-Item -ItemType Directory -Path $agentOutDir -Force | Out-Null
        Copy-Item -LiteralPath $agentPath -Destination (Join-Path $agentOutDir 'desiree-chat.md') -Force
    }
    if (Test-Path -LiteralPath $opencodeConfigPath) {
        Copy-Item -LiteralPath $opencodeConfigPath -Destination (Join-Path $outDir 'opencode.jsonc') -Force
    }
    if (Test-Path -LiteralPath $assetsPath) {
        $assetsOutDir = Join-Path $outDir 'assets'
        New-Item -ItemType Directory -Path $assetsOutDir -Force | Out-Null
        Get-ChildItem -LiteralPath $assetsPath -Force | Copy-Item -Destination $assetsOutDir -Force -Recurse
    }
}
Write-Host 'Desiree build complete.'
