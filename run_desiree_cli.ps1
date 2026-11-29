<#
    Desiree AI Core Hub - PowerShell terminal launcher.
    Runs the chat loop directly in this terminal, like any other console-based AI client.

    Examples:
      .\run_desiree_cli.ps1
      .\run_desiree_cli.ps1 -Mode offline
      .\run_desiree_cli.ps1 -Mode online -Vrm "C:\avatar.vrm"
      .\run_desiree_cli.ps1 -NoTts
#>
param(
    [ValidateSet('', 'auto', 'online', 'offline', 'opencode')]
    [string]$Mode = '',
    [string]$Vrm = '',
    [switch]$NoTts
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Definition
$exe = Join-Path $root 'bin\x64\Release\Desiree.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    $exe = Join-Path $root 'bin\x64\Debug\Desiree.exe'
}
if (-not (Test-Path -LiteralPath $exe)) {
    Write-Error "Desiree.exe not found. Build Desiree.sln in Visual Studio (x64) first."
    exit 1
}

$arguments = [System.Collections.Generic.List[string]]::new()
$arguments.Add('--cli')
if ($Mode)    { $arguments.Add("--$Mode") }
if ($Vrm)     { $arguments.Add('--vrm'); $arguments.Add($Vrm) }
if ($NoTts)   { $arguments.Add('--no-tts') }

& $exe @arguments
exit $LASTEXITCODE
