[CmdletBinding()]
param(
    [int]$MemoryMB = 2048,
    [switch]$Headless,
    [string]$Serial = 'stdio',
    [string]$Monitor = 'none',
    [switch]$Iso,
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

function Find-OvmfCode {
    $fromEnv = $env:ZENOX_OVMF_CODE
    if ($fromEnv -and (Test-Path $fromEnv)) { return $fromEnv }
    $qemuDir = Split-Path (Find-Qemu)
    foreach ($c in @(
        (Join-Path $qemuDir 'share\edk2-x86_64-code.fd'),
        (Join-Path $qemuDir '..\share\qemu\edk2-x86_64-code.fd')
    )) {
        if (Test-Path $c) { return (Resolve-Path $c).Path }
    }
    throw 'edk2-x86_64-code.fd was not found next to QEMU. Set ZENOX_OVMF_CODE to its path.'
}

$Qemu = Find-Qemu
$CodeFd = Find-OvmfCode
$BuildDir = Join-Path $Root 'build'
$EspDir   = Join-Path $BuildDir 'esp'
$Efi      = Join-Path $EspDir 'EFI\BOOT\BOOTX64.EFI'

if (-not (Test-Path $Efi)) { throw 'build\esp\EFI\BOOT\BOOTX64.EFI is missing. Run .\build.ps1 first.' }
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

# OVMF expects a 4 MiB pflash region: read-only CODE followed by writable VARS.
# A blank variable store is valid; OVMF initializes it on first boot.
$VarsRun = Join-Path $BuildDir 'OVMF_VARS.fd'
$VarsSize = 4MB - (Get-Item $CodeFd).Length
if ($FreshVars -or -not (Test-Path $VarsRun) -or (Get-Item $VarsRun).Length -ne $VarsSize) {
    [System.IO.File]::WriteAllBytes($VarsRun, (New-Object byte[] $VarsSize))
}

$QemuArgs = @(
    '-m', "${MemoryMB}M",
    '-machine', 'q35',
    '-drive', "if=pflash,format=raw,readonly=on,file=$CodeFd",
    '-drive', "if=pflash,format=raw,file=$VarsRun",
    '-vga', 'std',
    '-net', 'none',
    '-serial', $Serial,
    '-monitor', $Monitor,
    '-no-reboot'
)
if ($Iso) {
    $IsoFile = Join-Path $BuildDir 'zenox.iso'
    if (-not (Test-Path $IsoFile)) { throw 'build\zenox.iso is missing. Run .\build.ps1 first.' }
    $QemuArgs += @('-cdrom', $IsoFile)
} else {
    $QemuArgs += @('-drive', "format=raw,file=fat:rw:$EspDir")
}
if ($Headless) {
    $QemuArgs += @('-display', 'none')
}

Write-Host "Launching ZENOX OS in QEMU ($Qemu, ${MemoryMB} MiB) ..."
& $Qemu @QemuArgs
exit $LASTEXITCODE
