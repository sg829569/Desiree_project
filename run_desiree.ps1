<#
    Desiree AI Core Hub - GUI launcher (the .ps1 equivalent of Ghidra's ghidraRun.bat).
    Build the solution in Visual Studio first, then run this script from PowerShell.

    Examples:
      .\run_desiree.ps1
      .\run_desiree.ps1 -Offline
      .\run_desiree.ps1 -Mode offline
      .\run_desiree.ps1 -Vrm "C:\Users\sg829\Downloads\Mobile Devices\Lacrimosa\Lacrimosa.vrm"
      .\run_desiree.ps1 -Desktop

    By default the console follows data\gui.log live. AI reasoning and the offline
    model's short planning line are printed as indented "Thought" blocks.
    Use -NoLog for a detached launch with no console output.
#>
param(
    [string]$Build = 'Release',
    [switch]$NoLog,
    [ValidateSet('', 'auto', 'online', 'offline', 'opencode')]
    [string]$Mode = '',
    [switch]$Auto,
    [switch]$Online,
    [switch]$Offline,
    [switch]$OpenCode,
    [string]$Vrm = '',
    [ValidateSet('', 'idle', 'wave', 'nod', 'happy', 'think', 'shy', 'dance')]
    [string]$Anim = '',
    [switch]$NoTts,
    [switch]$Desktop,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$AppArgs
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Definition
$exe = Join-Path $root "bin\x64\$Build\Desiree.exe"

if (-not (Test-Path -LiteralPath $exe)) {
    $exe = Join-Path $root 'bin\x64\Debug\Desiree.exe'
}
if (-not (Test-Path -LiteralPath $exe)) {
    Write-Error "Desiree.exe not found. Open Desiree.sln in Visual Studio, select x64 + Release, and build first."
    exit 1
}

function Quote-LaunchArg([string]$value) {
    if ($value.Length -ge 2 -and $value.StartsWith('"') -and $value.EndsWith('"')) { return $value }
    if ($value -match '[\s"]') { return '"' + $value.Replace('"', '\"') + '"' }
    return $value
}

if ($Auto)     { $Mode = 'auto' }
if ($Online)   { $Mode = 'online' }
if ($Offline)  { $Mode = 'offline' }
if ($OpenCode) { $Mode = 'opencode' }

$launchArgs = [System.Collections.Generic.List[string]]::new()
if ($Mode)   { $launchArgs.Add("--$Mode") }
if ($Vrm)    { $launchArgs.Add('--vrm'); $launchArgs.Add((Quote-LaunchArg $Vrm)) }
if ($Anim)   { $launchArgs.Add('--anim'); $launchArgs.Add($Anim) }
if ($NoTts)  { $launchArgs.Add('--no-tts') }
if ($Desktop) { $launchArgs.Add('--desktop') }
foreach ($extra in @($AppArgs | Where-Object { -not [string]::IsNullOrWhiteSpace([string]$_) })) {
    $launchArgs.Add((Quote-LaunchArg ([string]$extra)))
}

$launchedAt = Get-Date
Write-Host "Launching Desiree from: $exe"
if ($launchArgs.Count -gt 0) {
    $process = Start-Process -FilePath $exe -ArgumentList $launchArgs.ToArray() -PassThru
} else {
    $process = Start-Process -FilePath $exe -PassThru
}
Write-Host "GUI PID: $($process.Id)"

if ($NoLog) { return }

$logDir = Join-Path (Split-Path -Parent $exe) 'data'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$log = Join-Path $logDir 'gui.log'
if (-not (Test-Path -LiteralPath $log)) { [System.IO.File]::WriteAllText($log, '') }
Write-Host "Following $log (the stream ends when the GUI closes; Ctrl+C only stops following)."
$cutoff = $launchedAt.AddSeconds(-2)
$script:lastNet = ''

function Show-GuiLogLine([string]$line) {
    if ($line -notmatch '^\[(?<ts>\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\]\s*(?<rest>.*)$') {
        Write-Host $line -ForegroundColor DarkGray
        return
    }
    $stamp = [datetime]::ParseExact($Matches['ts'], 'yyyy-MM-dd HH:mm:ss', $null)
    if ($stamp -lt $cutoff) { return }
    $rest = $Matches['rest']
    if ($rest -match '^\[(?<tag>[A-Z]+)\]\s*(?<msg>.*)$') {
        $tag = $Matches['tag']
        $msg = $Matches['msg']
    } else {
        $tag = 'INFO'
        $msg = $rest
    }
    if ($tag -eq 'NET') {
        if ($msg -eq $script:lastNet) { return }
        $script:lastNet = $msg
    }
    if ($tag -eq 'THINK') {
        Write-Host ('[{0}] Thought' -f $stamp.ToString('HH:mm:ss')) -ForegroundColor DarkCyan
        foreach ($thoughtLine in ($msg -split "`r?`n")) {
            if (-not [string]::IsNullOrWhiteSpace($thoughtLine)) {
                Write-Host ('    ' + $thoughtLine.Trim()) -ForegroundColor DarkCyan
            }
        }
        return
    }
    $color = switch ($tag) {
        'THINK'   { 'DarkCyan' }
        'REPLY'   { 'Green' }
        'AI'      { 'Yellow' }
        'TOOL'    { 'Magenta' }
        'ANIM'    { 'Blue' }
        'ERROR'   { 'Red' }
        'STATUS'  { 'DarkGray' }
        'NET'     { 'DarkYellow' }
        'SESSION' { 'White' }
        'STATE'   { 'Cyan' }
        'MODEL'   { 'DarkGreen' }
        default   { 'Gray' }
    }
    Write-Host ('[{0}] {1,-7} {2}' -f $stamp.ToString('HH:mm:ss'), $tag, $msg) -ForegroundColor $color
}

# Get-Content -Wait never returns when the file stops changing, even if the
# process that wrote it has exited. Follow the file directly and stop as soon
# as the GUI PID is gone, after draining any final lines.
$stream = [System.IO.File]::Open(
    $log,
    [System.IO.FileMode]::Open,
    [System.IO.FileAccess]::Read,
    ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
$reader = New-Object System.IO.StreamReader($stream, [System.Text.Encoding]::UTF8, $true)
try {
    while ($true) {
        while (($line = $reader.ReadLine()) -ne $null) { Show-GuiLogLine $line }
        if ($process.HasExited) {
            Start-Sleep -Milliseconds 200
            while (($line = $reader.ReadLine()) -ne $null) { Show-GuiLogLine $line }
            Write-Host "GUI PID $($process.Id) exited. Log stream closed." -ForegroundColor Red
            break
        }
        Start-Sleep -Milliseconds 250
    }
} finally {
    $reader.Dispose()
    $stream.Dispose()
}
