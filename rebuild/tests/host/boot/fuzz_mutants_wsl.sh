#!/bin/sh
# Shows that G9's fuzzer can fail: each mutant (one bound loosened in a copy
# of the sources under /tmp) must make fuzz_unified fail, by a sanitizer
# report or a CHECK. The real sources are not touched. Run from the
# repository root under WSL:  sh rebuild/tests/host/boot/fuzz_mutants_wsl.sh
set -u
root=$(pwd)/rebuild
bad=0
run_mutant() {   # name file sed-expression
    name=$1 file=$2 expr=$3
    d=$(mktemp -d /tmp/fzmut.XXXXXX)
    cp -r "$root/boot" "$d/boot"
    sed -i "$expr" "$d/boot/$file"
    if cmp -s "$root/boot/$file" "$d/boot/$file"; then
        echo "MUTANT $name: the expression changed nothing (stale mutant)"; bad=1; return
    fi
    if gcc -std=c11 -O1 -g -DBOOT_UNIFIED -fsanitize=address,undefined -fno-sanitize-recover=all \
        -I"$d/boot" -I"$root/tests/host" "$root/tests/host/boot/fuzz_unified.c" \
        "$d/boot/crc32.c" "$d/boot/image.c" "$d/boot/journal.c" "$d/boot/swap.c" "$d/boot/install.c" \
        "$d/boot/slotcheck.c" "$d/boot/vproto.c" "$d/boot/uflow.c" "$d/boot/uinstall.c" "$d/boot/proto.c" \
        "$d/boot/sysex7.c" -o "$d/fz" 2>"$d/build.txt" && \
       ASAN_OPTIONS=detect_leaks=0 "$d/fz" 2 >"$d/out.txt" 2>&1; then
        echo "MUTANT $name: NOT caught"; bad=1
    else
        why=$(grep -m1 -E 'ERROR: AddressSanitizer|runtime error|CHECK failed' "$d/out.txt" "$d/build.txt" | cut -c1-160)
        echo "mutant $name: caught: $why"
    fi
    rm -rf "$d"
}
run_mutant sysex7-out_max sysex7.c 's/if (o + k > out_max) {/if (o + k > out_max + 7u) {/'
run_mutant proto-sx-bound proto.c 's/if (s->sx_len < sizeof s->sx) {/if (s->sx_len <= sizeof s->sx) {/'
run_mutant vproto-block-limit vproto.c 's/if (v->blocks >= VPROTO_MAX_BLOCKS) {/if (v->blocks >= VPROTO_MAX_BLOCKS + 8u) {/'
run_mutant vproto-resent-block vproto.c 's/if (v->blocks \&\& num == v->last_block) {/if (0) {/'
run_mutant vproto-numbering vproto.c 's/if (v->blocks \&\& num != (uint8_t)(v->last_block + 1u)) {/if (0) {/'
run_mutant slotcheck-record-vectors slotcheck.c '0,/if (!vectors_sane(p)) {/s//if (0) {/'
[ $bad -eq 0 ] && echo "fuzz mutants: all caught" || { echo "fuzz mutants: FAIL"; exit 1; }
