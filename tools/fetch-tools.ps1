[CmdletBinding()]
param()

# Downloads the UEFI firmware (OVMF, release build) used to boot ZENOX OS in QEMU.
# The project itself needs Clang + lld-link, NASM and QEMU; see README.md.
$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
$OvmfDir = Join-Path $Root 'tools\ovmf'
New-Item -ItemType Directory -Force -Path $OvmfDir | Out-Null

$base = 'https://retrage.github.io/edk2-nightly/bin/'
$files = @('RELEASEX64_OVMF_CODE.fd', 'RELEASEX64_OVMF_VARS.fd')
foreach ($f in $files) {
    $dest = Join-Path $OvmfDir $f
    if (Test-Path $dest) {
        Write-Host "Already present: $f"
        continue
    }
    Write-Host "Downloading $f ..."
    Invoke-WebRequest -Uri ($base + $f) -OutFile $dest -UseBasicParsing
}
Get-ChildItem $OvmfDir | Format-Table Name, Length -AutoSize
