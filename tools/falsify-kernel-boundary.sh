#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Prove the kernel-boundary gate rejects each forbidden dependency.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
WORK=$(mktemp -d "$ROOT/build/falsify-kernel-boundary.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
cp -R base "$WORK/base"

if ! bash tools/check-kernel-boundary.sh "$WORK/base" >/dev/null; then
        echo 'baseline rejected by the boundary gate' >&2
        exit 1
fi
printf '  ok   baseline passes\n'

restore() {
        cp base/base.c "$WORK/base/base.c"
        cp base/include/object.h "$WORK/base/include/object.h"
}

expect_rejected() {
        local name=$1
        if bash tools/check-kernel-boundary.sh "$WORK/base" >/dev/null 2>&1; then
                echo "FAIL $name was not rejected" >&2
                exit 1
        fi
        printf '  ok   %s rejected\n' "$name"
}

restore
printf '#include "kernel/context.h"\n' >> "$WORK/base/base.c"
expect_rejected kernel-include

restore
printf '\ntypedef struct { unsigned long id; } process_t;\n' >> "$WORK/base/include/object.h"
expect_rejected process-type

restore
printf '\nextern long sys_motion_apply(const void *event);\n' >> "$WORK/base/base.c"
expect_rejected syscall-surface
