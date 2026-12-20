[CmdletBinding()]
param(
    [string]$Qemu = $env:ZENOX_QEMU
)

# Prepares the local UEFI firmware files used by run.ps1 and tools/test_boot.py.
# QEMU ships the x86_64 OVMF code image; the writable NVRAM store is generated
# blank because OVMF initializes an empty variable store on first boot.
$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
$BuildDir = Join-Path $Root 'build'
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

if (-not $Qemu) {
    foreach ($c in @(
        'C:\Program Files\qemu\qemu-system-x86_64.exe',
        'C:\Program Files (x86)\qemu\qemu-system-x86_64.exe'
    )) {
        if (Test-Path $c) { $Qemu = $c; break }
    }
}
if (-not $Qemu -or -not (Test-Path $Qemu)) {
    throw 'qemu-system-x86_64 was not found. Pass -Qemu PATH or set ZENOX_QEMU.'
}

$CodeCandidates = @(
    (Join-Path (Split-Path $Qemu) 'share\edk2-x86_64-code.fd'),
    (Join-Path (Split-Path $Qemu) '..\share\qemu\edk2-x86_64-code.fd')
)
$Code = $env:ZENOX_OVMF_CODE
if (-not $Code) {
    $Code = $CodeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Code -or -not (Test-Path $Code)) {
    throw 'edk2-x86_64-code.fd was not found next to QEMU. Set ZENOX_OVMF_CODE to its path.'
}
$Code = (Resolve-Path $Code).Path

$VarsSize = 4MB - (Get-Item $Code).Length
$Vars = Join-Path $BuildDir 'OVMF_VARS.fd'
[System.IO.File]::WriteAllBytes($Vars, (New-Object byte[] $VarsSize))

Write-Host "OVMF code : $Code"
Write-Host "VARS store: $Vars ($VarsSize bytes, blank)"
