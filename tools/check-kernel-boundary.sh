#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Reject microkernel mechanisms leaking into the motion base.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
BASE=${1:-base}
fail=0

if [ ! -d "$BASE" ]; then
        echo "missing base directory: $BASE" >&2
        exit 1
fi

if grep -RInE '#[[:space:]]*include[[:space:]]*[<"]kernel/' \
        --include='*.c' --include='*.h' "$BASE"; then
        echo "kernel mechanism included by the motion base" >&2
        fail=1
fi

if grep -RInE '\b(process_t|thread_t|address_space_t|endpoint_t|scheduler_t|syscall_t|process_id_t)\b' \
        --include='*.c' --include='*.h' "$BASE"; then
        echo "process/IPC type declared in the motion base" >&2
        fail=1
fi

if grep -nE '\bsys_[A-Za-z0-9_]+' "$BASE/base.c"; then
        echo "system-call surface leaked into base/base.c" >&2
        fail=1
fi

if [ "$fail" -ne 0 ]; then
        exit 1
fi
printf '  ok   base contains no kernel mechanism includes, process/IPC types or syscall surface\n'
