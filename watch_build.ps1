<#
    Rebuild Desiree automatically whenever a C++ source/project file changes.
    PowerShell scripts, config.json and markdown are deliberately ignored.

    Run from PowerShell:
      .\watch_build.ps1
#>
param(
    [ValidateRange(200, 10000)]
    [int]$DebounceMs = 900
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Definition
$build = Join-Path $root 'build.ps1'
$sourceRoot = Join-Path $root 'Desiree'
$solution = Join-Path $root 'Desiree.sln'
$patterns = @('*.cpp', '*.h', '*.hpp', '*.rc', '*.vcxproj', '*.vcxproj.filters')

function Get-SourceState {
    $items = @()
    foreach ($pattern in $patterns) {
        $items += @(Get-ChildItem -LiteralPath $sourceRoot -Recurse -File -Filter $pattern -ErrorAction SilentlyContinue)
    }
    $items += @(Get-Item -LiteralPath $solution -ErrorAction SilentlyContinue)
    $lines = foreach ($item in $items) {
        $item.FullName + '|' + $item.LastWriteTimeUtc.Ticks + '|' + $item.Length
    }
    return ($lines | Sort-Object) -join "`n"
}

if (-not (Test-Path -LiteralPath $build)) { throw 'build.ps1 is missing.' }

$state = Get-SourceState
Write-Host ('Watching C++ files under ' + $sourceRoot)
Write-Host 'Press Ctrl+C to stop.'

try {
    while ($true) {
        Start-Sleep -Milliseconds 700
        $current = Get-SourceState
        if ($current -eq $state) { continue }

        Start-Sleep -Milliseconds $DebounceMs
        $current = Get-SourceState
        if ($current -eq $state) { continue }

        Write-Host ('[' + (Get-Date -Format 'HH:mm:ss') + '] C++ changes detected; rebuilding Debug and Release...')
        & $build -Configuration Both
        if ($LASTEXITCODE -ne 0) {
            Write-Warning 'Automatic build failed. The watcher will retry on the next change.'
        } else {
            $state = Get-SourceState
            Write-Host ('[' + (Get-Date -Format 'HH:mm:ss') + '] Rebuild finished.')
        }
    }
} finally {
    Write-Host 'Build watcher stopped.'
}
