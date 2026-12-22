[CmdletBinding()]
param(
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$Root = $PSScriptRoot

function Find-Tool {
    param(
        [string]$Name,
        [string]$EnvVar,
        [string[]]$Candidates
    )
    $fromEnv = [Environment]::GetEnvironmentVariable($EnvVar)
    if ($fromEnv -and (Test-Path $fromEnv)) { return $fromEnv }
    foreach ($c in $Candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "Required tool '$Name' was not found. Install it or set $EnvVar to its full path."
}

$Clang = Find-Tool -Name 'clang' -EnvVar 'ZENOX_CLANG' -Candidates @(
    'C:\Program Files\LLVM\bin\clang.exe',
    'C:\Program Files (x86)\LLVM\bin\clang.exe'
)
$LldLink = Find-Tool -Name 'lld-link' -EnvVar 'ZENOX_LLD_LINK' -Candidates @(
    (Join-Path (Split-Path $Clang) 'lld-link.exe'),
    'C:\Program Files\LLVM\bin\lld-link.exe'
)
$Nasm = Find-Tool -Name 'nasm' -EnvVar 'ZENOX_NASM' -Candidates @(
    'C:\Program Files\NASM\nasm.exe',
    'C:\Program Files (x86)\NASM\nasm.exe'
)
$Python = Find-Tool -Name 'python' -EnvVar 'ZENOX_PYTHON' -Candidates @()
$LdLld = Find-Tool -Name 'ld.lld' -EnvVar 'ZENOX_LD_LLD' -Candidates @(
    (Join-Path (Split-Path $Clang) 'ld.lld.exe'),
    'C:\Program Files\LLVM\bin\ld.lld.exe'
)

$BuildDir = Join-Path $Root 'build'
$ObjDir   = Join-Path $BuildDir 'obj'
$EspDir   = Join-Path $BuildDir 'esp'
$OutDir   = Join-Path $EspDir 'EFI\BOOT'
$OutEfi   = Join-Path $OutDir 'BOOTX64.EFI'

if ($Clean) {
    if (Test-Path $ObjDir) { Remove-Item -Recurse -Force $ObjDir }
    if (Test-Path $OutEfi) { Remove-Item -Force $OutEfi }
    if (Test-Path (Join-Path $BuildDir 'zenox.map')) { Remove-Item -Force (Join-Path $BuildDir 'zenox.map') }
}
New-Item -ItemType Directory -Force -Path $ObjDir, $OutDir | Out-Null

$CFlags = @(
    '--target=x86_64-unknown-windows-msvc',
    '-ffreestanding',
    '-fno-stack-protector',
    '-mno-red-zone',
    '-mgeneral-regs-only',
    '-fno-builtin',
    '-fno-unwind-tables',
    '-fno-asynchronous-unwind-tables',
    '-fno-ident',
    '-O2',
    '-std=c11',
    '-Wall',
    '-Wextra',
    '-Werror'
)

$CxxFlags = @(
    '--target=x86_64-unknown-windows-msvc',
    '-ffreestanding',
    '-fno-stack-protector',
    '-mno-red-zone',
    '-mgeneral-regs-only',
    '-fno-builtin',
    '-fno-unwind-tables',
    '-fno-asynchronous-unwind-tables',
    '-fno-ident',
    '-fno-exceptions',
    '-fno-rtti',
    '-fno-threadsafe-statics',
    '-fno-use-cxa-atexit',
    '-nostdinc++',
    '-O2',
    '-std=c++20',
    '-Wall',
    '-Wextra',
    '-Werror'
)

Write-Host "Toolchain : $(& $Clang --version | Select-Object -First 1)"
Write-Host "Linker    : $LldLink"
Write-Host "Assembler : $(& $Nasm -v)"

# Static ELF64 user program (embedded into the kernel image below).
$UserDir = Join-Path $Root 'user'
$UserOut = Join-Path $BuildDir 'user'
New-Item -ItemType Directory -Force -Path $UserOut | Out-Null
$UserInc = @('-I', $UserDir)
$UserRtDir = Join-Path $UserDir 'runtime'
$UserRtOut = Join-Path $UserOut 'rt'
New-Item -ItemType Directory -Force -Path $UserRtOut | Out-Null
$RuntimeObjs = @()
foreach ($rt in 'crt', 'syscall', 'string', 'malloc', 'stdlib', 'printf', 'zxtext') {
    $rtObj = Join-Path $UserRtOut ($rt + '.o')
    & $Clang --target=x86_64-unknown-elf -ffreestanding -fno-stack-protector -mno-red-zone `
        -mcmodel=large -O2 -nostdlib -Wall -Wextra -Werror @UserInc `
        -c (Join-Path $UserRtDir ($rt + '.c')) -o $rtObj
    if ($LASTEXITCODE -ne 0) { throw "User runtime compile failed: $rt" }
    $RuntimeObjs += $rtObj
}
# The kernel's font data is the single font implementation; user space links it.
$fontObj = Join-Path $UserRtOut 'font8x16.o'
& $Clang --target=x86_64-unknown-elf -ffreestanding -O2 -nostdlib -Wall -Wextra -Werror `
    -c (Join-Path $Root 'src/font8x16.c') -o $fontObj
if ($LASTEXITCODE -ne 0) { throw 'User font compile failed' }
$RuntimeObjs += $fontObj
foreach ($prog in 'hello', 'init', 'args', 'libtest', 'shell', 'cat', 'inptest', 'shmtest', 'compositor', 'surftest', 'winclient', 'desktop') {
    $UserObj = Join-Path $UserOut ($prog + '.o')
    $UserElf = Join-Path $UserOut ($prog + '.elf')
    & $Clang --target=x86_64-unknown-elf -ffreestanding -fno-stack-protector -mno-red-zone `
        -mcmodel=large -O2 -nostdlib -Wall -Wextra -Werror @UserInc `
        -c (Join-Path $UserDir ($prog + '.c')) -o $UserObj
    if ($LASTEXITCODE -ne 0) { throw "User program compile failed: $prog" }
    if ($prog -eq 'hello') {
        & $LdLld -T (Join-Path $UserDir 'user.ld') --no-dynamic-linker -o $UserElf $UserObj
    } else {
        & $LdLld -T (Join-Path $UserDir 'user.ld') --no-dynamic-linker -o $UserElf $UserObj @RuntimeObjs
    }
    if ($LASTEXITCODE -ne 0) { throw "User program link failed: $prog" }
    Write-Host ("User ELF  : {0} ({1:N0} bytes)" -f $UserElf, (Get-Item $UserElf).Length)
}

$Objects = New-Object System.Collections.Generic.List[string]
$CSources = Get-ChildItem -Path (Join-Path $Root 'src') -Filter '*.c' | Sort-Object Name
$CxxSources = Get-ChildItem -Path (Join-Path $Root 'src') -Filter '*.cpp' | Sort-Object Name

foreach ($src in $CSources) {
    $obj = Join-Path $ObjDir ($src.BaseName + '.obj')
    & $Clang @CFlags -c $src.FullName -o $obj
    if ($LASTEXITCODE -ne 0) { throw "C compile failed: $($src.Name)" }
    $Objects.Add($obj) | Out-Null
}

foreach ($src in $CxxSources) {
    $obj = Join-Path $ObjDir ($src.BaseName + '.obj')
    & $Clang @CxxFlags -c $src.FullName -o $obj
    if ($LASTEXITCODE -ne 0) { throw "C++ compile failed: $($src.Name)" }
    $Objects.Add($obj) | Out-Null
}

$AsmFiles = @(
    @{ Src = 'src\arch\isr.asm';     Obj = 'isr.obj' },
    @{ Src = 'src\arch\cpu.asm';     Obj = 'cpu_asm.obj' },
    @{ Src = 'src\arch\entry.asm';   Obj = 'entry.obj' },
    @{ Src = 'src\arch\fault.asm';   Obj = 'fault_asm.obj' },
    @{ Src = 'src\arch\thread.asm';  Obj = 'thread_asm.obj' },
    @{ Src = 'src\arch\syscall.asm'; Obj = 'syscall_asm.obj' },
    @{ Src = 'src\arch\usermode.asm'; Obj = 'usermode_asm.obj' },
    @{ Src = 'src\arch\user_elf.asm'; Obj = 'user_elf_asm.obj' }
)
foreach ($a in $AsmFiles) {
    $srcPath = Join-Path $Root $a.Src
    $objPath = Join-Path $ObjDir $a.Obj
    & $Nasm -f win64 -O2 -I $Root -o $objPath $srcPath
    if ($LASTEXITCODE -ne 0) { throw "Assembly failed: $($a.Src)" }
    $Objects.Add($objPath) | Out-Null
}

$MapFile = Join-Path $BuildDir 'zenox.map'
$LinkArgs = @(
    '/nologo',
    '/subsystem:efi_application',
    '/entry:efi_entry',
    '/nodefaultlib',
    '/machine:x64',
    "/out:$OutEfi",
    "/map:$MapFile"
) + $Objects.ToArray()

& $LldLink @LinkArgs
if ($LASTEXITCODE -ne 0) { throw 'Link failed' }

$size = (Get-Item $OutEfi).Length
Write-Host ("Built {0} ({1:N0} bytes) -> {2}" -f 'BOOTX64.EFI', $size, $OutEfi)

$Iso = Join-Path $BuildDir 'zenox.iso'
& $Python (Join-Path $Root 'tools\make_iso.py') --esp $EspDir --output $Iso
if ($LASTEXITCODE -ne 0) { throw 'ISO generation failed' }
