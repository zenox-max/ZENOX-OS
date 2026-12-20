[CmdletBinding()]
param(
    [int]$MemoryMB = 256,
    [switch]$Headless,
    [string]$Serial = 'stdio',
    [string]$Monitor = 'none',
    [switch]$FreshVars
)

$ErrorActionPreference = 'Stop'
$Root = $PSScriptRoot

function Find-Qemu {
    $fromEnv = $env:ZENOX_QEMU
    if ($fromEnv -and (Test-Path $fromEnv)) { return $fromEnv }
    foreach ($c in @(
        'C:\Program Files\qemu\qemu-system-x86_64.exe',
        'C:\Program Files (x86)\qemu\qemu-system-x86_64.exe'
    )) {
        if (Test-Path $c) { return $c }
    }
    $cmd = Get-Command 'qemu-system-x86_64' -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw 'qemu-system-x86_64 was not found. Install QEMU or set ZENOX_QEMU.'
}

$Qemu = Find-Qemu
$BuildDir = Join-Path $Root 'build'
$EspDir   = Join-Path $BuildDir 'esp'
$Efi       = Join-Path $EspDir 'EFI\BOOT\BOOTX64.EFI'
$CodeFd   = Join-Path $Root 'tools\ovmf\RELEASEX64_OVMF_CODE.fd'
$VarsSrc  = Join-Path $Root 'tools\ovmf\RELEASEX64_OVMF_VARS.fd'
$VarsRun  = Join-Path $BuildDir 'OVMF_VARS.fd'

if (-not (Test-Path $Efi)) { throw 'build\esp\EFI\BOOT\BOOTX64.EFI is missing. Run .\build.ps1 first.' }
if (-not (Test-Path $CodeFd) -or -not (Test-Path $VarsSrc)) {
    throw 'OVMF firmware is missing from tools\ovmf. Run .\tools\fetch-tools.ps1 first.'
}
if ($FreshVars -or -not (Test-Path $VarsRun)) {
    Copy-Item -Force $VarsSrc $VarsRun
}

$QemuArgs = @(
    '-m', "${MemoryMB}M",
    '-drive', "if=pflash,format=raw,readonly=on,file=$CodeFd",
    '-drive', "if=pflash,format=raw,file=$VarsRun",
    '-drive', "format=raw,file=fat:rw:$EspDir",
    '-vga', 'std',
    '-net', 'none',
    '-serial', $Serial,
    '-monitor', $Monitor,
    '-no-reboot'
)
if ($Headless) {
    $QemuArgs += @('-display', 'none')
}

Write-Host "Launching ZENOX OS in QEMU ($Qemu) ..."
& $Qemu @QemuArgs
exit $LASTEXITCODE
