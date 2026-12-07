#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Prove the timed-motion suite rejects unsafe implementations.
# Every mutation is compiled in a disposable copy; the source tree is untouched.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH; fi
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/falsify-timed.XXXXXX")
mkdir -p "$WORK/tests/host"
cp -R base "$WORK/"
cp tests/host/test_timed.c "$WORK/tests/host/"
cp base/object.c "$WORK/original.c"

run_case() {
        local name=$1 expected=${2:-} rc=0
        local log="$ROOT/build/timed-$name.log"
        "${HOST_CC:-clang}" -std=gnu11 -O1 -g -Wall -Wextra -Werror \
                -I"$WORK/base/include" "$WORK/tests/host/test_timed.c" \
                -o "$WORK/test.exe"
        "$WORK/test.exe" > "$log" 2>&1 || rc=$?
        if [ -z "$expected" ]; then
                [ "$rc" -eq 0 ] || { echo "FAIL baseline; see $log"; exit 1; }
        else
                [ "$rc" -eq 1 ] && grep -Fq "FAIL $expected" "$log" || {
                        echo "FAIL $name did not trigger its assertion; see $log"
                        exit 1
                }
        fi
        printf '  ok   %s (test exit=%s)\n' "$name" "$rc"
}

run_case baseline

grep -Fq 'o->timed.command_sequence = o->device_status.command_sequence;' "$WORK/original.c"
sed 's/o->timed.command_sequence = o->device_status.command_sequence;/o->timed.command_sequence = 0;/' \
        "$WORK/original.c" > "$WORK/base/object.c"
run_case detached-sequence 'a timed task arms the accepted command'

grep -Fq 'if (driver_ok && zero_attempt) {' "$WORK/original.c"
sed 's/if (driver_ok && zero_attempt) {/if (driver_ok || zero_attempt) {/' \
        "$WORK/original.c" > "$WORK/base/object.c"
run_case accept-failed-zero 'driver refusal of zero is not reported as accepted or stopped'

# Treat a failed sample as fresh current evidence.
sed '/if (!sampled_ok ||/,/o->timed.rule.max_sample_age_ns)) {/c\
        if (false) {' "$WORK/original.c" > "$WORK/base/object.c"
run_case stale-feedback-stop 'a failed sample resets the quiet hold'

grep -Fq 'if (timed_active(o) || o->timed.state == OBJECT_TIMED_CONFIRMED_STOP)' "$WORK/original.c"
sed 's/if (timed_active(o) || o->timed.state == OBJECT_TIMED_CONFIRMED_STOP)/if (0)/' \
        "$WORK/original.c" > "$WORK/base/object.c"
run_case inherited-device-task 'replacing the device interrupts the active task'

grep -Fq 'now_ns > UINT64_MAX - o->timed.run_ns' "$WORK/original.c"
sed 's/now_ns > UINT64_MAX - o->timed.run_ns/0/' \
        "$WORK/original.c" > "$WORK/base/object.c"
run_case wrapped-deadline 'deadline overflow interrupts before nonzero dispatch'

grep -Fq 'timed_interrupt(o, OBJECT_TIMED_E_FRAME);' "$WORK/original.c"
sed '/timed_interrupt(o, OBJECT_TIMED_E_FRAME);/d' \
        "$WORK/original.c" > "$WORK/base/object.c"
run_case broken-frame-continues 'a broken ancestor interrupts the task and suppresses dispatch'

grep -Fq 'timed_interrupt(o, OBJECT_TIMED_E_REPLACED);' "$WORK/original.c"
sed 's/timed_interrupt(o, OBJECT_TIMED_E_REPLACED);/(void)0;/' \
        "$WORK/original.c" > "$WORK/base/object.c"
run_case replacement-without-interrupt 'a new command interrupts the old task before dispatch'

printf 'Evidence: %s/build/timed-*.log\nTemporary copy: %s\n' "$ROOT" "$WORK"
