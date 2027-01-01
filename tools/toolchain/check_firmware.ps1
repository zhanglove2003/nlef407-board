# tools/toolchain/check_firmware.ps1
# 用真实 ARM 交叉编译器 (arm-none-eabi-gcc) 对 firmware/*.c 做 Cortex-M4 语法/编译检查
# 用法（在工程根目录 E:\Aiproject\鸿蒙单片机 下）：
#   pwsh -File tools/toolchain/check_firmware.ps1            # -fsyntax-only -Werror
#   pwsh -File tools/toolchain/check_firmware.ps1 -Objects   # 生成 .o 到 tools/toolchain/_build_check 并统计体积
param(
    [switch]$Objects
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root
$bin = Join-Path $root 'tools\toolchain\arm-none-eabi-gcc\bin'
$gcc = Join-Path $bin 'arm-none-eabi-gcc.exe'
$size = Join-Path $bin 'arm-none-eabi-size.exe'
if (-not (Test-Path $gcc)) { throw "未找到 $gcc，请先按 docs/TOOLCHAIN_SETUP.md 安装工具链" }

# gcc 需要可写的临时目录；沙箱环境下系统 TEMP 可能不可写，统一指到 tools/toolchain/_tmp
$tmp = Join-Path $root 'tools\toolchain\_tmp'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$env:TEMP = $tmp; $env:TMP = $tmp

$srcs = @(
    'firmware/algo/algo_core.c',
    'firmware/algo/aliyun_auth.c',
    'firmware/sensor_drv.c',
    'firmware/app_monitor.c',
    'firmware/iot_mqtt.c',
    'firmware/app_main.c'
)
$common = @('-mcpu=cortex-m4','-mthumb','-mfpu=fpv4-sp-d16','-mfloat-abi=hard','-std=c99',
            '-Wall','-Wextra','-Werror',
            '-Ifirmware/stubs','-Ifirmware/include','-Ifirmware/algo','-Ifirmware')
$fail = 0
if ($Objects) {
    $objDir = Join-Path $root 'tools\toolchain\_build_check'
    New-Item -ItemType Directory -Force -Path $objDir | Out-Null
    $objs = @()
    foreach ($s in $srcs) {
        $o = Join-Path $objDir ([IO.Path]::GetFileNameWithoutExtension($s) + '.o')
        & $gcc @common -O2 -c $s -o $o
        Write-Host ("[{0}] exit={1}" -f $s, $LASTEXITCODE)
        if ($LASTEXITCODE -ne 0) { $fail++ } else { $objs += $o }
    }
    if ($objs.Count -gt 0) { & $size @objs }
} else {
    foreach ($s in $srcs) {
        $out = & $gcc @common -fsyntax-only $s 2>&1 | Out-String
        Write-Host ("[{0}] exit={1}" -f $s, $LASTEXITCODE)
        if ($out.Trim()) { Write-Host $out.Trim() }
        if ($LASTEXITCODE -ne 0) { $fail++ }
    }
}
if ($fail -gt 0) { Write-Host "FAIL: $fail 个文件未通过"; exit 1 }
Write-Host 'PASS: 全部 6 个固件源文件通过 arm-none-eabi-gcc 检查'
