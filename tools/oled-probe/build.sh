#!/bin/sh
# Run inside a fresh directory on the designated opi host only.
set -eu
umask 077
export LC_ALL=C
export PATH="$HOME/ohos-nlef407/arm-gnu-toolchain-14.2.rel1-aarch64-arm-none-eabi/bin:/usr/bin:/bin"
test "$(uname -m)" = aarch64
test "$(hostname)" = MyOpi
arm-none-eabi-gcc --version | head -1
flags="-mcpu=cortex-m4 -mthumb -mfloat-abi=soft -ffreestanding -fno-builtin -fno-stack-protector -fno-unwind-tables -Os -Wall -Wextra -Werror"
arm-none-eabi-gcc $flags -c start.S -o start.o
arm-none-eabi-gcc $flags -std=c11 -fstack-usage -c probe.c -o probe.o
arm-none-eabi-gcc $flags -nostdlib -T sram.ld -Wl,--build-id=none,-Map=probe.map,--fatal-warnings start.o probe.o -o probe.elf
arm-none-eabi-objcopy -O binary probe.elf probe.bin
arm-none-eabi-objcopy -O ihex probe.elf probe.hex
arm-none-eabi-objcopy -I ihex -O binary probe.hex recovered.bin
cmp probe.bin recovered.bin
arm-none-eabi-readelf -lW probe.elf
arm-none-eabi-size probe.elf
arm-none-eabi-nm -n probe.elf > probe.nm
arm-none-eabi-nm -u probe.elf > undefined.txt
test ! -s undefined.txt
arm-none-eabi-objdump -d probe.elf > probe.dis
cat probe.su
gcc -std=c11 -O2 -Wall -Wextra -Werror -DHOST_TRACE probe.c -o trace
python3 -B verify.py
sha256sum start.S sram.ld probe.c verify.py build.sh probe.bin probe.hex probe.elf > SHA256SUMS
sha256sum -c SHA256SUMS
cat SHA256SUMS
