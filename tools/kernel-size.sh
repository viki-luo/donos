#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build before measuring: never reuse an unknown default image.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH; fi
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/kernel-baseline.XXXXXX")
REPORT="$WORK/report.txt"
# MSYS2 does not necessarily expose git on PATH.
GIT=git
if ! command -v git >/dev/null && [ -x '/c/Program Files/Git/cmd/git.exe' ]; then
    GIT='/c/Program Files/Git/cmd/git.exe'
fi
{
    printf 'commit=%s\n' "$("$GIT" rev-parse HEAD)"
    if [ -n "$("$GIT" status --porcelain)" ]; then echo 'worktree=dirty'; else echo 'worktree=clean'; fi
    echo 'configuration=SELFTEST=0 BRAIN=minimal DRIVERS=none FAULT_TEST= BOOT_TRACE='
    clang --version
    ld.lld --version
    nasm --version
    echo 'source_lines=physical lines, including comments and blank lines; C sources only'
    total=0
    for f in base/base.c base/fixed.c base/object.c base/quat.c; do
        n=$(awk 'END {print NR}' "$f"); total=$((total + n)); printf '%s=%s\n' "$f" "$n"
    done
    echo "base_runtime_total=$total"
    for scope in kernel user arch; do
        if [ ! -d "$scope" ]; then echo "$scope=not implemented (directory absent)"; continue; fi
        n=$(find "$scope" -type f -name '*.c' -exec awk 'END { print NR }' {} \; |
            awk '{sum += $1} END {print sum+0}')
        echo "$scope=$n C source lines"
    done
    for arch in x86_64 riscv64; do
        make ARCH="$arch" SELFTEST=0 BRAIN=minimal DRIVERS=none FAULT_TEST= BOOT_TRACE= \
             BUILD="$WORK/$arch" > "$WORK/build-$arch.log" 2>&1 || {
            cat "$WORK/build-$arch.log"; exit 1;
        }
        image="$WORK/$arch/donos.bin"
        test -s "$image"
        sha256sum "$image"
        cat "$WORK/$arch/.build-config"
    done
    SELFTEST=0 IMAGE_ROOT="$WORK" bash tools/size.sh
} | tee "$REPORT"
cp "$REPORT" build/kernel-baseline-report.txt
echo "Baseline evidence and build logs: $WORK"
