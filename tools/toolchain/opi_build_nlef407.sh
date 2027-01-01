#!/usr/bin/env bash
# Run on the prepared Orange Pi. The source snapshot uses example credentials.
set -euo pipefail
umask 077
if [[ $(uname -sm) != "Linux aarch64" || -n ${WSL_DISTRO_NAME:-} ]]; then
    echo "Run this script on the ARM64 Orange Pi." >&2
    exit 2
fi
root="$HOME/ohos-nlef407"
sdk="$root/openharmony-v4.0-release"
fw="$root/input/firmware"
app="$sdk/device/board/newland/nlef407/example/C8_coldchain"
out="$sdk/out/nlef407/nlef407"
export PATH="$root/env/bin:$root/host/gn-cipd:$root/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin:/usr/local/bin:/usr/bin:/bin"
export PYTHONNOUSERSITE=1

exec 9>"$root/.build.lock"
flock -n 9 || { echo "Another build is running" >&2; exit 1; }
if [[ ! "$app" -ef "$fw" || -e "$fw/device_triples.h" || ! -f "$fw/device_triples.example.h" ]]; then
    echo "Check C8_coldchain and the example-only firmware snapshot." >&2
    exit 1
fi

cd "$fw"
gcc -std=c99 -Wall -Wextra -Werror -O0 -Ialgo host_test/test_algo.c \
    algo/algo_core.c algo/aliyun_auth.c -lm -o "$root/host/test_algo"
"$root/host/test_algo" > "$root/logs/test_algo.log"
tail -1 "$root/logs/test_algo.log"

cd "$sdk"
# Use the vendor hb and the two firmware targets. Keep unrelated Linux tools out.
python3 build/hb/main.py build -p nlef407@newland --target-cpu arm \
    --ccache=false --ninja-args=-j6 -T OHOS_Image build_kernel_image \
    2>&1 | tee "$root/logs/build.log"

cd "$out"
for image in OHOS_Image{,.bin,.hex,.map}; do test -s "$image"; done
arm-none-eabi-nm -u OHOS_Image > "$root/logs/undefined.txt"
test ! -s "$root/logs/undefined.txt"
arm-none-eabi-nm --defined-only OHOS_Image > "$root/logs/symbols.txt"
for symbol in LOS_Start ColdChainEntry app_monitor_init sensor_drv_init iot_mqtt_start ColdChainVoiceCmd; do
    grep -q " $symbol$" "$root/logs/symbols.txt" || { echo "Missing $symbol" >&2; exit 1; }
done
arm-none-eabi-objcopy -I ihex -O binary OHOS_Image.hex "$root/logs/from-hex.bin"
cmp OHOS_Image.bin "$root/logs/from-hex.bin"
python3 - <<'PY'
from pathlib import Path
from struct import unpack_from

image = Path("OHOS_Image.bin").read_bytes()
sp, reset = unpack_from("<II", image)
flash = 0x08000000
if len(image) > 1024**2 or not (0x20000000 < sp <= 0x20020000 and sp % 8 == 0):
    raise SystemExit("Check STM32F407 flash size and initial stack pointer")
if not (reset & 1 and flash <= reset - 1 < flash + len(image)):
    raise SystemExit("Invalid Thumb reset vector")
print(f"Verified BIN/HEX, {len(image)} bytes, SP={sp:#x}, reset={reset:#x}")
PY
arm-none-eabi-size OHOS_Image
sha256sum OHOS_Image OHOS_Image.bin OHOS_Image.hex OHOS_Image.map > SHA256SUMS
sha256sum -c SHA256SUMS
echo "Verified firmware with example credentials in $out"
