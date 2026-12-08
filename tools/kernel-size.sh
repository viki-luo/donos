#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Report source and image baselines without hiding OS mechanisms in tests.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH; fi

lines() {
        awk 'END { print NR }' "$1"
}

sum_named() {
        local label=$1
        shift
        local total=0 n
        printf '%s\n' "[$label]"
        for file in "$@"; do
                n=$(lines "$file")
                printf '  %-24s %6u lines\n' "$file" "$n"
                total=$((total + n))
        done
        printf '  %-24s %6u lines\n' 'TOTAL' "$total"
}

sum_tree() {
        local label=$1 dir=$2
        local total=0
        if [ -d "$dir" ]; then
                total=$(find "$dir" -type f -name '*.c' -exec awk 'END { print NR }' {} \; |
                        awk '{ sum += $1 } END { print sum + 0 }')
        fi
        printf '  %-24s %6u lines\n' "$label" "$total"
}

sum_named 'base runtime (not base self-tests)' \
        base/base.c base/fixed.c base/object.c base/quat.c
sum_named 'base evidence (excluded from release)' base/bench.c base/verify.c
sum_tree 'kernel mechanisms' kernel
sum_tree 'user services' user
sum_tree 'architecture code' arch

if [ -f build/x86_64/donos.bin ] && [ -f build/riscv64/donos.bin ]; then
        SELFTEST=0 tools/size.sh
else
        echo 'Image baseline not measured: build both release images first (make ARCH=x86_64; make ARCH=riscv64).'
fi
