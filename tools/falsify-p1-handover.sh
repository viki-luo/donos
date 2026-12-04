#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Prove that the handover regression test rejects each broken contract.
# Mutations and binaries live in a disposable copy; sources are never edited.
set -euo pipefail

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then
        export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH
fi
HOST_CC=${HOST_CC:-clang}
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/falsify-handover.XXXXXX")
mkdir -p "$WORK/tests/host"
cp -R base brain "$WORK/"
cp tests/host/test_handover.c "$WORK/tests/host/"
cp "$WORK/brain/control.c" "$WORK/control.original"
cp "$WORK/brain/handover.c" "$WORK/handover.original"

# Refuse to silently produce an unchanged mutant after a source refactor.
grep -Fq 'resolved != FRAME_WORLD && !base_wire_valid(resolved)' "$WORK/control.original"
grep -Fq 'resolved = (frame == WIRE_NONE) ? FRAME_WORLD : frame;' "$WORK/control.original"
grep -Fq 'if (!control_set_frame(&fresh, frame))' "$WORK/handover.original"

run_case() {
        local name=$1 expected=${2:-} rc=0
        local log="$ROOT/build/p1-handover-$name.log"
        "$HOST_CC" -std=gnu11 -O1 -g -Wall -Wextra -Werror \
                -I"$WORK/base/include" -I"$WORK/brain/include" \
                "$WORK/tests/host/test_handover.c" -o "$WORK/probe.exe"
        "$WORK/probe.exe" > "$log" 2>&1 || rc=$?
        if [ -z "$expected" ]; then
                if [ "$rc" -ne 0 ]; then
                        printf 'FAIL baseline exited %s; see %s\n' "$rc" "$log"
                        exit 1
                fi
        elif [ "$rc" -ne 1 ] || ! grep -Fq "FAIL $expected" "$log"; then
                printf 'FAIL %s did not trigger the expected assertion; see %s\n' "$name" "$log"
                exit 1
        fi
        printf '  ok   %s (test exit=%s)\n' "$name" "$rc"
}

run_case baseline

# Broken contract 1: treat the world sentinel as a device wire.
sed 's/resolved != FRAME_WORLD \&\& !base_wire_valid(resolved)/!base_wire_valid(resolved)/' \
        "$WORK/control.original" > "$WORK/brain/control.c"
run_case world-as-wire 'the world reference can be selected explicitly'

# Broken contract 2: write the candidate frame before checking its lifetime.
sed '/resolved = (frame == WIRE_NONE) ? FRAME_WORLD : frame;/a\
        c->frame = resolved;' "$WORK/control.original" > "$WORK/brain/control.c"
run_case write-before-validation 'a stale reference is refused without changing the loop'

# Broken contract 3: a failed install removes the running controller.
cp "$WORK/control.original" "$WORK/brain/control.c"
awk '
        /if \(!control_set_frame\(&fresh, frame\)\)/ {
                print
                print "        { control_uninstall(cs); return false; }"
                getline
                next
        }
        { print }
' "$WORK/handover.original" > "$WORK/brain/handover.c"
run_case uninstall-on-failure 'a failed framed install preserves every controller field'

printf 'Evidence: %s/build/p1-handover-*.log\n' "$ROOT"
printf 'Temporary copy: %s\n' "$WORK"
