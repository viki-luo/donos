#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Prove each audit regression rejects its defect. Every mutant is compiled in
# a disposable copy; the source tree is never changed.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
if [ -d /ucrt64/bin ]; then export PATH=/usr/bin:/bin:/ucrt64/bin:$PATH; fi
mkdir -p build
WORK=$(mktemp -d "$ROOT/build/falsify-audit.XXXXXX")
mkdir -p "$WORK/tests/host"
cp -R base drivers "$WORK/"
cp tests/host/test_audit.c "$WORK/tests/host/"

run_case() {
        local name=$1 expected=${2:-} rc=0
        local log="$ROOT/build/audit-$name.log"
        "${HOST_CC:-clang}" -std=gnu11 -O1 -g -Wall -Wextra -Werror \
                -I"$WORK/base/include" -I"$WORK/drivers/include" \
                "$WORK/tests/host/test_audit.c" -o "$WORK/test.exe"
        "$WORK/test.exe" > "$log" 2>&1 || rc=$?
        if [ -z "$expected" ]; then
                [ "$rc" -eq 0 ] || { echo "FAIL baseline; see $log"; exit 1; }
        else
                # A rejected mutant either fails the assertion or dies on it.
                # Either outcome means the defect did not pass the suite.
                if [ "$rc" -eq 1 ] && grep -Fq "FAIL $expected" "$log"; then
                        :
                elif grep -Eqi 'Segmentation fault|Illegal instruction' "$log" \
                     || [ "$rc" -ge 128 ]; then
                        printf '  note %s: mutant died (exit=%s)\n' "$name" "$rc"
                else
                        echo "FAIL $name did not trigger its assertion; see $log"
                        exit 1
                fi
        fi
        printf '  ok   %s (test exit=%s)\n' "$name" "$rc"
}

run_case baseline

cp base/object.c "$WORK/object.original"
cp base/fixed.c "$WORK/fixed.original"
cp drivers/motion/wheel_adapter.c "$WORK/wheel.original"

restore() {
        cp "$WORK/object.original" "$WORK/base/object.c"
        cp "$WORK/fixed.original" "$WORK/base/fixed.c"
        cp "$WORK/wheel.original" "$WORK/drivers/motion/wheel_adapter.c"
}

# Defect 1: accept a device's orientation without validating it.
restore
grep -Fq '!quaternion_is_rotation(sampled.orientation, 0))' "$WORK/object.original"
sed 's/!quaternion_is_rotation(sampled.orientation, 0))/0)/' \
        "$WORK/object.original" > "$WORK/base/object.c"
run_case pose-unvalidated 'a non-unit pose is not accepted as feedback'

# Defect 2: remove the scaling guard, so CORDIC sees the raw extremes and
# the result is no longer the correct -pi.
restore
grep -Fq 'atan2 is scale-invariant. Compute magnitudes' "$WORK/fixed.original"
python3 - "$WORK/fixed.original" "$WORK/base/fixed.c" <<'PY'
import sys
src = open(sys.argv[1], encoding="utf-8").read()
old = """        {
                u64 ax = x < 0 ? (u64)(-(x + 1)) + 1u : (u64)x;
                u64 ay = y < 0 ? (u64)(-(y + 1)) + 1u : (u64)y;

                if (ax > (1ULL << 60) || ay > (1ULL << 60)) {
                        ax >>= 2;
                        ay >>= 2;
                        x = x < 0 ? -(motion_fixed_t)ax : (motion_fixed_t)ax;
                        y = y < 0 ? -(motion_fixed_t)ay : (motion_fixed_t)ay;
                }
        }
"""
assert old in src
open(sys.argv[2], "w", encoding="utf-8").write(src.replace(old, "", 1))
PY
run_case atan2-negate 'atan2(0, INT64_MIN) lands on -pi within 1e-4'

# Defect 3: model the unchecked inversion's observable behaviour: INT64_MIN
# is reported as a successful wrapped output instead of being refused.
restore
grep -Fq 'fixed_neg_checked(v_mps, &v)' "$WORK/wheel.original"
python3 - "$WORK/wheel.original" "$WORK/drivers/motion/wheel_adapter.c" <<'PY'
import sys
src = open(sys.argv[1], encoding="utf-8").read()
old = """        if (p->invert) {
                if (fixed_neg_checked(v_mps, &v) != FIXED_OK)
                        return false;
        } else {
                v = v_mps;
        }"""
new = """        if (p->invert && v_mps == INT64_MIN) {
                *counts_per_s = v_mps;
                return true;
        }
        v = p->invert ? -v_mps : v_mps;"""
assert old in src
open(sys.argv[2], "w", encoding="utf-8").write(src.replace(old, new, 1))
PY
run_case adapter-negate 'an inverted wheel refuses INT64_MIN'

# Defect 4: keep the confirmed-stop timestamp across a device change.
restore
grep -Fq 'o->timed.confirmed_stop_at_ns = 0;' "$WORK/object.original"
sed '/o->timed.confirmed_stop_at_ns = 0;$/d' "$WORK/object.original" \
        > "$WORK/base/object.c"
run_case stop-timestamp-kept 'the old stop confirmation does not survive the device change'

printf 'Evidence: %s/build/audit-*.log\nTemporary copy: %s\n' "$ROOT" "$WORK"