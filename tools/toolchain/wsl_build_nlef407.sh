#!/usr/bin/env bash
# wsl_build_nlef407.sh — 在 WSL Ubuntu 26.04 里一键重跑 nlef407 全量构建（已实测 2026-12-28 10:05 build success）
# 前置：/home/snow/oh_build/openharmony-v4.0-release 已解压；/home/snow/oh_build/hbvenv 为 Python3.9 + 源码树 build/hb
# 说明：所有补丁只改 WSL 内源码副本（/home/snow/oh_build），不动 Windows 工程目录里的 firmware/ 源码。
set -u
export PATH="/home/snow/oh_build/hbvenv/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
SRC=/home/snow/oh_build/openharmony-v4.0-release
OUT="$SRC/out/nlef407/nlef407"
LOG=/home/snow/oh_build/build.log

# --- 补丁 1：GCC 14 把若干告警升级为 error，降回 warning（OH 4.0 按 GCC 10 编写） ---
CFG="$SRC/device/board/newland/nlef407/liteos_m/config.gni"
[ -f "$CFG.orig" ] || cp "$CFG" "$CFG.orig"
if ! grep -q "GCC14 compat" "$CFG"; then
python3 - "$CFG" <<'PYEOF'
import sys
p=sys.argv[1]; s=open(p).read()
old='board_cflags += board_opt_flags'
new='''# GCC14 compat: GCC 14 默认把以下诊断升级为 error，OH 4.0 原始代码按 GCC 10 编写，降回 warning
board_cflags += [
  "-Wno-error=incompatible-pointer-types",
  "-Wno-error=int-conversion",
  "-Wno-error=implicit-function-declaration",
  "-Wno-error=return-type",
  "-Wno-error=implicit-int",
]
board_cflags += board_opt_flags'''
assert old in s
open(p,'w').write(s.replace(old,new,1))
PYEOF
fi

# --- 补丁 2：litebus 适配层缺 pthread 头与 kernel 头路径 ---
LB="$SRC/device/board/newland/nlef407/liteos_m/drivers/litebus"
python3 - "$LB" <<'PYEOF'
import sys, os
lb=sys.argv[1]
h=os.path.join(lb,"adapter/liteos_m/lb_adapter.h"); s=open(h).read()
if "#include <pthread.h>" not in s:
    open(h,"w").write(s.replace("#include <stdio.h>","#include <stdio.h>\n#include <pthread.h> /* patched: WSL build */",1))
g=os.path.join(lb,"BUILD.gn"); s=open(g).read()
if "kal/libc/newlib/porting/include" not in s:
    for tok in ('include_dirs = [ \n','include_dirs = [\n'):
        if tok in s:
            s=s.replace(tok, tok+'        "//kernel/liteos_m/kal/libc/newlib/porting/include",\n        "//kernel/liteos_m/kal/posix/include",\n        "//kernel/liteos_m/kernel/include",\n        "//kernel/liteos_m/utils",\n        "//kernel/liteos_m/components/cpup",\n',1)
            open(g,"w").write(s); break
PYEOF

# --- 补丁 3：厂商头文件笔误 int WifiStaDisconnect(voids) -> (void)（GCC14 下是 error） ---
sed -i 's/int WifiStaDisconnect(voids);/int WifiStaDisconnect(void);/' \
  "$SRC/device/board/newland/nlef407/liteos_m/drivers/lwip_adapter/include/wifi_sta/wifi_sta_app.h"

# --- 补丁 4：uart.h 缺 <stdint.h> ---
UART="$SRC/device/board/newland/nlef407/liteos_m/drivers/shell_adapter/include/uart.h"
grep -q "stdint.h" "$UART" || sed -i '1i #include <stdint.h>' "$UART"

# --- 补丁 5：littlefs.h 缺 UINT32（依赖 los_compiler.h） ---
LF="$SRC/device/board/newland/nlef407/liteos_m/drivers/fs/littlefs/include/littlefs.h"
if ! grep -q "los_compiler.h" "$LF"; then
  python3 - "$LF" <<'PYEOF'
import sys
p=sys.argv[1]; lines=[l for l in open(p).read().splitlines(True) if "patched: WSL build" not in l]
lines.insert(0,'#include "los_compiler.h" /* patched: WSL build, provides UINT32 */\n')
open(p,"w").writelines(lines)
PYEOF
fi

# --- 补丁 6：hc-gen 宿主机工具在 GCC15 libstdc++ 下缺 <cstdint>/<cstdio> 等 ---
MK="$SRC/drivers/hdf_core/framework/tools/hc-gen/Makefile"
if ! grep -q "force-include" "$MK"; then
python3 - "$MK" <<'PYEOF'
import sys
p=sys.argv[1]; s=open(p).read()
old="CXX_FLAGS := -std=gnu++14 -s"
new="CXX_FLAGS := -std=gnu++14 -s -include cstdint -include cstdio -include cstring -include cstdlib -include cinttypes # force-include for GCC15"
assert old in s
open(p,"w").write(s.replace(old,new,1))
PYEOF
rm -rf "$SRC/drivers/hdf_core/framework/tools/hc-gen/build" "$OUT/obj/drivers/hdf_core/framework/tools/hc-gen"
fi

# --- 构建 ---
cd "$SRC" || exit 1
date
timeout 1700 /home/snow/oh_build/hbvenv/bin/hb build -f > "$LOG" 2>&1
rc=$?
echo "hb_exit=$rc"
date
grep -E "FAILED:|error:|ERROR at|build success|Cost time" "$LOG" | cut -c1-240 | head -20
if [ $rc -eq 0 ]; then
  ls -la "$OUT"/OHOS_Image.bin "$OUT"/OHOS_Image.hex
  sha256sum "$OUT"/OHOS_Image.bin "$OUT"/OHOS_Image.hex
fi
exit $rc