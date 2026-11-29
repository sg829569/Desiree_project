param(
    [switch]$Remove,
    [switch]$NoElevate
)

$ErrorActionPreference = 'Stop'

$scriptPath = $MyInvocation.MyCommand.Path
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin -and -not $NoElevate) {
    $args = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $scriptPath + '"'))
    if ($Remove) { $args += '-Remove' }
    $args += '-NoElevate'
    Start-Process -FilePath 'powershell.exe' -ArgumentList $args -Verb RunAs -Wait
    Write-Host "Elevated registry step finished."
    return
}

if (-not $isAdmin) {
    throw "Administrator rights are required: SAPI enumerates machine voice tokens from HKLM."
}

$source = 'HKLM:\SOFTWARE\Microsoft\Speech_OneCore\Voices\Tokens\MSTTS_V110_deDE_KatjaM'
$targets = @(
    'HKLM:\SOFTWARE\Microsoft\Speech\Voices\Tokens\TTS_MS_DE-DE_KATJA_11.0',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Speech\Voices\Tokens\TTS_MS_DE-DE_KATJA_11.0'
)
$oldPerUser = 'HKCU:\SOFTWARE\Microsoft\Speech\Voices\Tokens\TTS_MS_DE-DE_KATJA_11.0'
$name = 'Microsoft Katja Desktop - German'

if (Test-Path -LiteralPath $oldPerUser) {
    Remove-Item -LiteralPath $oldPerUser -Recurse -Force
}

if ($Remove) {
    foreach ($target in $targets) {
        if (Test-Path -LiteralPath $target) {
            Remove-Item -LiteralPath $target -Recurse -Force
            Write-Host "Removed SAPI voice token: $target"
        }
    }
    return
}

if (-not (Test-Path -LiteralPath $source)) {
    throw "Katja OneCore voice token not found: $source"
}

foreach ($target in $targets) {
    New-Item -Path $target -Force | Out-Null
    Set-ItemProperty -LiteralPath $target -Name '(default)' -Value $name
    New-ItemProperty -LiteralPath $target -Name '407' -Value $name -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $target -Name 'CLSID' -Value '{179F3D56-1B0B-42B2-A962-59B7EF59FE1B}' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $target -Name 'LangDataPath' -Value 'C:\WINDOWS\Speech_OneCore\Engines\TTS\de-DE\MSTTSLocdeDE.dat' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $target -Name 'VoicePath' -Value 'C:\WINDOWS\Speech_OneCore\Engines\TTS\de-DE\M1031Katja' -PropertyType String -Force | Out-Null

    $attributes = Join-Path $target 'Attributes'
    New-Item -Path $attributes -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'Age' -Value 'Adult' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'Gender' -Value 'Female' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'Language' -Value '407' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'Name' -Value 'Microsoft Katja Desktop' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'SharedPronunciation' -Value '' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'SpLexicon' -Value '{0655E396-25D0-11D3-9C26-00C04F8EF87C}' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'Vendor' -Value 'Microsoft' -PropertyType String -Force | Out-Null
    New-ItemProperty -LiteralPath $attributes -Name 'Version' -Value '11.0' -PropertyType String -Force | Out-Null

    Write-Host "Installed SAPI voice token: $target"
}
Write-Host "New processes should now see: $name"
