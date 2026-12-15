param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$CRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot = Split-Path -Parent $CRoot
$SdkRoot = Join-Path (Split-Path -Parent $RepoRoot) "dabao-sdk"
$CrossBin = Join-Path $SdkRoot "xpack-riscv-none-elf-gcc-15.2.0-1\bin"

$Gcc = Join-Path $CrossBin "riscv-none-elf-gcc.exe"
$SizeTool = Join-Path $CrossBin "riscv-none-elf-size.exe"

if (-not (Test-Path $Gcc)) {
    throw "Expected RISC-V GCC not found at: $Gcc"
}

$BuildDir = Join-Path $CRoot "build"
if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item -Recurse -Force $BuildDir
}
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$ArchFlags = @("-march=rv32imac_zicsr_zifencei", "-mabi=ilp32")
$C99StrictFlags = @(
    "-std=c99", "-Os", "-Wall", "-Wextra", "-Werror", "-pedantic",
    "-ffreestanding", "-fno-tree-loop-distribute-patterns", "-g",
    "-I$CRoot\include"
)

Write-Host "=== Compiler Version ==="
& $Gcc --version | Select-Object -First 2

$CoreSources = @(
    (Join-Path $CRoot "src\pal_prng.c"),
    (Join-Path $CRoot "src\pal_isa.c"),
    (Join-Path $CRoot "src\pal_genome.c"),
    (Join-Path $CRoot "src\pal_memory.c"),
    (Join-Path $CRoot "src\pal_env.c"),
    (Join-Path $CRoot "src\pal_organism.c"),
    (Join-Path $CRoot "src\pal_lineage.c"),
    (Join-Path $CRoot "src\pal_simulation.c"),
    (Join-Path $CRoot "src\pal_mutate.c"),
    (Join-Path $CRoot "src\pal_interp.c")
)

$FoundationObjs = @()
$StateObjs = @()
$MutateObjs = @()
$InterpObjs = @()
Write-Host "`n=== Compiling Core ISO C99 Modules ==="
foreach ($src in $CoreSources) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($src)
    $obj = Join-Path $BuildDir ($name + ".o")
    & $Gcc @ArchFlags @C99StrictFlags -c $src -o $obj
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $src" }
    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_memory")) {
        $FoundationObjs += $obj
    }
    if ($name -notin @("pal_mutate", "pal_interp")) {
        $StateObjs += $obj
    }
    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_organism", "pal_mutate")) {
        $MutateObjs += $obj
    }
    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_env", "pal_organism", "pal_mutate", "pal_interp")) {
        $InterpObjs += $obj
    }
    Write-Host "  OK: $(Split-Path -Leaf $src)"
}

Write-Host "`n=== Compiling RV32 Emulator Test Harnesses ==="
$Crt0Obj = Join-Path $BuildDir "crt0_emu.o"
& $Gcc @ArchFlags -g -c (Join-Path $CRoot "platform\rv32_emu\crt0_emu.S") -o $Crt0Obj
if ($LASTEXITCODE -ne 0) { throw "crt0_emu.S failed" }

$UartObj = Join-Path $BuildDir "emu_uart.o"
& $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot "platform\rv32_emu\emu_uart.c") -o $UartObj
if ($LASTEXITCODE -ne 0) { throw "emu_uart.c failed" }

$TestFundObj = Join-Path $BuildDir "test_foundation.o"
& $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot "tests\test_foundation.c") -o $TestFundObj
if ($LASTEXITCODE -ne 0) { throw "test_foundation.c failed" }

$TestStateObj = Join-Path $BuildDir "test_runtime_state.o"
& $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot "tests\test_runtime_state.c") -o $TestStateObj
if ($LASTEXITCODE -ne 0) { throw "test_runtime_state.c failed" }

$TestMutObj = Join-Path $BuildDir "test_mutate.o"
& $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot "tests\test_mutate.c") -o $TestMutObj
if ($LASTEXITCODE -ne 0) { throw "test_mutate.c failed" }

$TestInterpObj = Join-Path $BuildDir "test_interp.o"
& $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot "tests\test_interp.c") -o $TestInterpObj
if ($LASTEXITCODE -ne 0) { throw "test_interp.c failed" }

$LdScript = Join-Path $CRoot "platform\rv32_emu\link_emu.ld"

$FundElf = Join-Path $BuildDir "test_foundation.elf"
$FundLink = $FoundationObjs + @($Crt0Obj, $UartObj, $TestFundObj)
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $FundElf @FundLink -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_foundation.elf" }

$StateElf = Join-Path $BuildDir "test_runtime_state.elf"
$StateLink = $StateObjs + @($Crt0Obj, $UartObj, $TestStateObj)
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $StateElf @StateLink -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_runtime_state.elf" }

$MutElf = Join-Path $BuildDir "test_mutate.elf"
$MutLink = $MutateObjs + @($Crt0Obj, $UartObj, $TestMutObj)
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $MutElf @MutLink -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_mutate.elf" }

$InterpElf = Join-Path $BuildDir "test_interp.elf"
$InterpLink = $InterpObjs + @($Crt0Obj, $UartObj, $TestInterpObj)
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $InterpElf @InterpLink -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_interp.elf" }

Write-Host "`n=== Section Sizes (Foundation, State, Mutation, Interpreter) ==="
& $SizeTool -A $InterpElf
& $SizeTool $InterpObjs $FundElf $StateElf $MutElf $InterpElf
