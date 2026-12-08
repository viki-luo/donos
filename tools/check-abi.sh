#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH; fi
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/abi-check.XXXXXX")
CC=${HOST_CC:-clang}
for arch in x86_64 riscv64; do
    "$CC" --target="$arch-unknown-none-elf" -ffreestanding -std=c11 \
        -Wall -Wextra -Werror -Iinclude -c tests/host/abi_layout.c -o "$WORK/$arch.o"
    echo "  ok   $arch ABI layout"
done
"$CC" -std=c11 -Wall -Wextra -Werror -Iinclude tests/host/test_abi.c -o "$WORK/test.exe"
"$WORK/test.exe"
mkdir -p "$WORK/include/donos"
python3 - "$WORK" <<'PY'
from pathlib import Path
import sys
work = Path(sys.argv[1])
src = Path('include/donos/abi_v1.h').read_text(encoding='utf-8')
mutations = {
    'width': ('uint64_t wire;', 'uint32_t wire;'),
    'payload': ('uint64_t payload[12];', 'uint64_t payload[10];'),
    'reserved': ('event->size_bytes != sizeof(*event) || event->reserved0 ||',
                 'event->size_bytes != sizeof(*event) ||'),
}
for name, (old, new) in mutations.items():
    assert src.count(old) == 1, name
    target = work / name / 'donos'
    target.mkdir(parents=True)
    (target / 'abi_v1.h').write_text(src.replace(old, new), encoding='utf-8')
PY
# A changed member width may occupy existing padding; pin its own width too.
for mutant in width payload; do
    if "$CC" -std=c11 -Wall -Wextra -Werror -I"$WORK/$mutant" \
         -c tests/host/abi_layout.c -o "$WORK/bad.o" > "$WORK/$mutant.log" 2>&1; then
        echo "FAIL ABI layout mutant $mutant compiled"; exit 1
    fi
    grep -q 'static assertion failed' "$WORK/$mutant.log" || { cat "$WORK/$mutant.log"; exit 1; }
    echo "  ok   ABI $mutant mutation rejected at compile time"
done
"$CC" -std=c11 -Wall -Wextra -Werror -I"$WORK/reserved" tests/host/test_abi.c -o "$WORK/bad.exe"
rc=0
"$WORK/bad.exe" > "$WORK/reserved.log" 2>&1 || rc=$?
[ "$rc" -eq 1 ] && grep -q 'FAIL reserved field' "$WORK/reserved.log"
echo '  ok   ABI reserved-field mutation rejected at runtime'
echo "ABI evidence: $WORK"
