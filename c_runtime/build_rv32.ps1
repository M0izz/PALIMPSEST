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
    (Join-Path $CRoot "src\pal_mutate.c"),
    (Join-Path $CRoot "src\pal_repro.c"),
    (Join-Path $CRoot "src\pal_interp.c"),
    (Join-Path $CRoot "src\pal_metrics.c"),
    (Join-Path $CRoot "src\pal_metrics_summary.c"),
    (Join-Path $CRoot "src\pal_simulation.c"),
    (Join-Path $CRoot "src\pal_hal.c"),
    (Join-Path $CRoot "src\pal_entropy.c"),
    (Join-Path $CRoot "src\pal_checkpoint.c"),
    (Join-Path $CRoot "src\pal_observer.c")
)

$FoundationObjs = @()
$StateObjs = @()
$MutateObjs = @()
$InterpObjs = @()
$ReproObjs = @()
$SimObjs = @()
$PlatObjs = @()

Write-Host "`n=== Compiling Core ISO C99 Modules ==="
foreach ($src in $CoreSources) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($src)
    $obj = Join-Path $BuildDir ($name + ".o")
    & $Gcc @ArchFlags @C99StrictFlags -c $src -o $obj
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $src" }

    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_memory")) {
        $FoundationObjs += $obj
    }
    if ($name -notin @("pal_metrics_summary", "pal_hal", "pal_entropy", "pal_checkpoint", "pal_observer")) {
        $StateObjs += $obj
        $SimObjs += $obj
    }
    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_organism", "pal_mutate")) {
        $MutateObjs += $obj
    }
    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_env", "pal_organism", "pal_mutate", "pal_interp")) {
        $InterpObjs += $obj
    }
    if ($name -in @("pal_prng", "pal_isa", "pal_genome", "pal_memory", "pal_env", "pal_organism", "pal_lineage", "pal_mutate", "pal_repro")) {
        $ReproObjs += $obj
    }
    if ($name -eq "pal_metrics_summary") {
        $SimObjs += $obj
    }
    $PlatObjs += $obj
    Write-Host "  OK: $(Split-Path -Leaf $src)"
}

Write-Host "`n=== Compiling RV32 Emulator Test Harnesses ==="
$Crt0Obj = Join-Path $BuildDir "crt0_emu.o"
& $Gcc @ArchFlags -g -c (Join-Path $CRoot "platform\rv32_emu\crt0_emu.S") -o $Crt0Obj
if ($LASTEXITCODE -ne 0) { throw "crt0_emu.S failed" }

$UartObj = Join-Path $BuildDir "emu_uart.o"
& $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot "platform\rv32_emu\emu_uart.c") -o $UartObj
if ($LASTEXITCODE -ne 0) { throw "emu_uart.c failed" }

$TestTargets = @(
    @{ Name = "test_foundation"; Src = "tests\test_foundation.c" },
    @{ Name = "test_runtime_state"; Src = "tests\test_runtime_state.c" },
    @{ Name = "test_mutate"; Src = "tests\test_mutate.c" },
    @{ Name = "test_interp"; Src = "tests\test_interp.c" },
    @{ Name = "test_repro"; Src = "tests\test_repro.c" },
    @{ Name = "test_sim"; Src = "tests\test_sim.c" },
    @{ Name = "m214_batch"; Src = "tests\m214_batch.c" },
    @{ Name = "test_platform"; Src = "tests\test_platform.c" }
)

$TestObjs = @{}
foreach ($t in $TestTargets) {
    $tobj = Join-Path $BuildDir ($t.Name + ".o")
    & $Gcc @ArchFlags @C99StrictFlags "-I$CRoot\platform\rv32_emu" -c (Join-Path $CRoot $t.Src) -o $tobj
    if ($LASTEXITCODE -ne 0) { throw "$($t.Src) failed" }
    $TestObjs[$t.Name] = $tobj
}

$LdScript = Join-Path $CRoot "platform\rv32_emu\link_emu.ld"

$FundElf = Join-Path $BuildDir "test_foundation.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $FundElf @($FoundationObjs + @($Crt0Obj, $UartObj, $TestObjs["test_foundation"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_foundation.elf" }

$StateElf = Join-Path $BuildDir "test_runtime_state.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $StateElf @($StateObjs + @($Crt0Obj, $UartObj, $TestObjs["test_runtime_state"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_runtime_state.elf" }

$MutElf = Join-Path $BuildDir "test_mutate.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $MutElf @($MutateObjs + @($Crt0Obj, $UartObj, $TestObjs["test_mutate"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_mutate.elf" }

$InterpElf = Join-Path $BuildDir "test_interp.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $InterpElf @($InterpObjs + @($Crt0Obj, $UartObj, $TestObjs["test_interp"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_interp.elf" }

$ReproElf = Join-Path $BuildDir "test_repro.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $ReproElf @($ReproObjs + @($Crt0Obj, $UartObj, $TestObjs["test_repro"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_repro.elf" }

$SimElf = Join-Path $BuildDir "test_sim.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $SimElf @($SimObjs + @($Crt0Obj, $UartObj, $TestObjs["test_sim"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_sim.elf" }

$M214Elf = Join-Path $BuildDir "m214_batch.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $M214Elf @($SimObjs + @($Crt0Obj, $UartObj, $TestObjs["m214_batch"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: m214_batch.elf" }

$PlatElf = Join-Path $BuildDir "test_platform.elf"
& $Gcc @ArchFlags -T $LdScript -nostdlib "-Wl,--gc-sections" -o $PlatElf @($PlatObjs + @($Crt0Obj, $UartObj, $TestObjs["test_platform"])) -lgcc
if ($LASTEXITCODE -ne 0) { throw "Linking failed: test_platform.elf" }

Write-Host "`n=== Section Sizes ==="
& $SizeTool -A $SimElf | Select-Object -First 20
& $SizeTool (Join-Path $BuildDir "pal_repro.o") (Join-Path $BuildDir "pal_metrics.o") (Join-Path $BuildDir "pal_metrics_summary.o") (Join-Path $BuildDir "pal_simulation.o") $FundElf $StateElf $MutElf $InterpElf $ReproElf $SimElf $M214Elf $PlatElf
