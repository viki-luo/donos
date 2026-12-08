#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/falsify-kernel-boundary.XXXXXX")
cp -R base "$WORK/base"
mkdir -p "$WORK/kernel"
printf '/* Dependency fixture, no runtime code. */\n' > "$WORK/kernel/context.h"
bash tools/check-kernel-boundary.sh "$WORK/base"
restore() {
    cp base/base.c "$WORK/base/base.c"
    cp base/include/object.h "$WORK/base/include/object.h"
}
reject() {
    local name=$1 expected=$2 rc=0
    bash tools/check-kernel-boundary.sh "$WORK/base" > "$WORK/$name.log" 2>&1 || rc=$?
    [ "$rc" -eq 1 ] && grep -q "$expected" "$WORK/$name.log" || {
        echo "FAIL boundary mutation $name"; cat "$WORK/$name.log"; exit 1;
    }
    echo "  ok   boundary $name rejected"
}
restore
printf '\n#include "kernel/context.h"\n' >> "$WORK/base/base.c"
reject direct 'kernel dependency'
restore
printf '\n#include "../kernel/context.h"\n' >> "$WORK/base/base.c"
reject relative 'kernel dependency'
restore
printf '#include "kernel/context.h"\n' > "$WORK/bridge.h"
printf '\n#include "../bridge.h"\n' >> "$WORK/base/base.c"
reject transitive 'kernel dependency'
restore
printf '\ntypedef struct { unsigned long id; } process_t;\n' >> "$WORK/base/include/object.h"
reject process-type 'process/IPC type'
restore
printf '\nextern long sys_motion_apply(const void *event);\n' >> "$WORK/base/base.c"
reject syscall-surface 'syscall surface'
restore
printf '\n#include "missing-boundary-fixture.h"\n' >> "$WORK/base/base.c"
reject analysis-error 'dependency analysis failed'
echo "Boundary evidence: $WORK"
