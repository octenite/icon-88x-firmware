#!/bin/sh
# Gate G9 for the unified bootloader: fuzz_unified.c built with
# AddressSanitizer and UndefinedBehaviorSanitizer (Linux gcc; MinGW has
# neither), every finding fatal. Run from the repository root under WSL:
#
#   sh rebuild/tests/host/boot/fuzz_wsl.sh [scale]      (default 50)
#
# The build goes to /tmp; nothing is installed.
set -eu
scale=${1:-50}
root=rebuild
out=/tmp/fuzz_unified_asan
gcc --version | head -1
gcc -std=c11 -O1 -g -Wall -Wextra -Werror -DBOOT_UNIFIED \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$root/boot" -I"$root/tests/host" \
    "$root/tests/host/boot/fuzz_unified.c" \
    "$root/boot/crc32.c" "$root/boot/image.c" "$root/boot/journal.c" "$root/boot/swap.c" \
    "$root/boot/install.c" "$root/boot/slotcheck.c" "$root/boot/vproto.c" "$root/boot/uflow.c" \
    "$root/boot/uinstall.c" "$root/boot/proto.c" "$root/boot/sysex7.c" \
    -o "$out"
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
    "$out" "$scale"
echo "fuzz_unified (ASan+UBSan, scale $scale): PASS"
