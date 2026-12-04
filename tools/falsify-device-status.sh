#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Run device-status mutations in a disposable source copy, never in the tree.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH; fi
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/falsify-device.XXXXXX")
cp -R base monitor "$WORK/"
mkdir -p "$WORK/tests/host"
cp tests/host/test_device.c "$WORK/tests/host/"
cp base/object.c "$WORK/original"
run_case() {
        local name=$1 assertion=${2:-} rc=0
        local log="$ROOT/build/device-status-$name.log"
        "${HOST_CC:-clang}" -std=gnu11 -O1 -g -Wall -Wextra -Werror \
                -I"$WORK/base/include" -I"$WORK/monitor/include" \
                "$WORK/tests/host/test_device.c" -o "$WORK/test.exe"
        "$WORK/test.exe" > "$log" 2>&1 || rc=$?
        if [ -z "$assertion" ]; then
                [ "$rc" -eq 0 ] || { echo "FAIL baseline; see $log"; exit 1; }
        else
                [ "$rc" -eq 1 ] && grep -Fq "FAIL $assertion" "$log" || {
                        echo "FAIL $name did not trigger expected failure; see $log"; exit 1;
                }
        fi
        printf '  ok   %s (test exit=%s)\n' "$name" "$rc"
}
run_case baseline
grep -Fq 'OBJECT_DISPATCH_ACCEPTED : OBJECT_DISPATCH_FAILED;' "$WORK/original"
sed 's/OBJECT_DISPATCH_ACCEPTED : OBJECT_DISPATCH_FAILED;/OBJECT_DISPATCH_ACCEPTED : OBJECT_DISPATCH_ACCEPTED;/' \
        "$WORK/original" > "$WORK/base/object.c"
run_case lost-driver-failure 'driver failure is visible while feedback still succeeds'
grep -Fq 'o->device_status.sample_attempt_at_ns = now_ns;' "$WORK/original"
sed '/o->device_status.sample_attempt_at_ns = now_ns;/a\
                o->device_status.sample_success_at_ns = now_ns;' \
        "$WORK/original" > "$WORK/base/object.c"
run_case forged-sample-time 'failed feedback retains its timestamp but is not fresh'
grep -Fq 'o->device_status.dispatch = OBJECT_DISPATCH_PENDING;' "$WORK/original"
sed '/o->device_status.dispatch = OBJECT_DISPATCH_PENDING;/d' \
        "$WORK/original" > "$WORK/base/object.c"
run_case inherited-receipt 'a new command cannot inherit the previous receipt'
printf 'Logs: %s/build/device-status-*.log\nTemporary copy: %s\n' "$ROOT" "$WORK"
