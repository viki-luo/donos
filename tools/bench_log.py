#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate DONos bench JSONL logs; never manufacture hardware evidence."""
import argparse
import json
import sys
from pathlib import Path

REQUIRED = (
    "timestamp_ns", "command_sequence", "command_linear_q", "command_angular_q",
    "dispatch_result", "dispatch_at_ns", "sample_result",
    "sample_attempt_at_ns", "sample_success_at_ns", "measured_linear_q",
    "measured_angular_q", "measured_position_q", "frame_wire", "feedback_age_ns",
)
DISPATCH = {"pending", "accepted", "failed", "blocked_frame", "no_callback", "blocked_timed"}
SAMPLE = {"untried", "ok", "failed", "no_callback"}
TIMED = {"none", "armed", "running", "expired", "zero_requested",
         "zero_accepted", "confirmed_stop", "interrupted"}
TIMES = ("requested_at_ns", "started_at_ns", "deadline_ns", "expired_at_ns",
         "zero_requested_at_ns", "zero_accepted_at_ns", "stop_since_ns",
         "confirmed_stop_at_ns", "stop_max_sample_age_ns")


def integer(record, key, line, optional=False):
    if optional and key not in record:
        return None
    value = record.get(key)
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise ValueError(f"line {line}: {key} must be a nonnegative integer")
    return value


def validate(records):
    errors = []
    previous = 0
    counts = {"dispatch": {name: 0 for name in DISPATCH},
              "sample": {name: 0 for name in SAMPLE},
              "timed": {name: 0 for name in TIMED}}
    max_age = 0
    for number, record in enumerate(records, 1):
        try:
            for key in REQUIRED:
                if key not in record:
                    raise ValueError(f"line {number}: missing {key}")
            now = integer(record, "timestamp_ns", number)
            if now < previous:
                raise ValueError(f"line {number}: timestamp moved backward")
            previous = now
            for key in REQUIRED:
                if key not in ("dispatch_result", "sample_result"):
                    integer(record, key, number)
            dispatch = record["dispatch_result"]
            sample = record["sample_result"]
            if dispatch not in DISPATCH:
                raise ValueError(f"line {number}: unknown dispatch_result {dispatch!r}")
            if sample not in SAMPLE:
                raise ValueError(f"line {number}: unknown sample_result {sample!r}")
            counts["dispatch"][dispatch] += 1
            counts["sample"][sample] += 1
            dispatch_at = integer(record, "dispatch_at_ns", number)
            attempt = integer(record, "sample_attempt_at_ns", number)
            success = integer(record, "sample_success_at_ns", number)
            age = integer(record, "feedback_age_ns", number)
            if dispatch_at > now or attempt > now or success > now:
                raise ValueError(f"line {number}: an observation is later than the record")
            if success and age != now - success:
                raise ValueError(f"line {number}: feedback_age_ns disagrees with the clock")
            if not success and age != 0:
                raise ValueError(f"line {number}: age without a successful sample")
            max_age = max(max_age, age)
            timed = record.get("timed_state", "none")
            if timed not in TIMED:
                raise ValueError(f"line {number}: unknown timed_state {timed!r}")
            counts["timed"][timed] += 1
            for key in TIMES:
                integer(record, key, number, optional=True)
            zero_req = record.get("zero_requested_at_ns", 0)
            zero_acc = record.get("zero_accepted_at_ns", 0)
            confirmed = record.get("confirmed_stop_at_ns", 0)
            if zero_acc and (not zero_req or zero_acc < zero_req):
                raise ValueError(f"line {number}: zero acceptance precedes its request")
            if confirmed and (not zero_acc or confirmed < zero_acc):
                raise ValueError(f"line {number}: stop confirmation lacks accepted zero")
            if dispatch == "failed" and zero_acc == now:
                raise ValueError(f"line {number}: failed driver accepted zero in the same record")
            if timed == "confirmed_stop" and not confirmed:
                raise ValueError(f"line {number}: confirmed state lacks confirmation time")
            if confirmed:
                if sample != "ok" or not success:
                    raise ValueError(f"line {number}: stop uses missing or stale feedback")
                age_limit = record.get("stop_max_sample_age_ns")
                if age_limit is not None and confirmed - success > age_limit:
                    raise ValueError(f"line {number}: confirmation exceeds the sample-age rule")
        except ValueError as error:
            errors.append(str(error))
    return errors, {"records": len(records), "counts": counts, "max_feedback_age_ns": max_age}


def load(path):
    records = []
    with Path(path).open(encoding="utf-8") as stream:
        for line, text in enumerate(stream, 1):
            if not text.strip():
                continue
            try:
                value = json.loads(text)
            except json.JSONDecodeError as error:
                raise ValueError(f"line {line}: invalid JSON: {error.msg}") from error
            if not isinstance(value, dict):
                raise ValueError(f"line {line}: each record must be a JSON object")
            records.append(value)
    if not records:
        raise ValueError("the log has no records")
    return records


def record(now, **changes):
    value = {
        "timestamp_ns": now, "command_sequence": 1, "command_linear_q": 0,
        "command_angular_q": 0, "dispatch_result": "accepted", "dispatch_at_ns": now,
        "sample_result": "ok", "sample_attempt_at_ns": now,
        "sample_success_at_ns": now, "measured_linear_q": 0,
        "measured_angular_q": 0, "measured_position_q": 0,
        "frame_wire": 0, "feedback_age_ns": 0, "timed_state": "none",
    }
    value.update(changes)
    return value


def self_test():
    good = [
        record(1, command_linear_q=100),
        record(2, dispatch_result="failed"),
        record(3, sample_result="failed", feedback_age_ns=1, sample_success_at_ns=2),
        record(4, zero_requested_at_ns=4, zero_accepted_at_ns=4,
               confirmed_stop_at_ns=4, timed_state="confirmed_stop",
               stop_max_sample_age_ns=0),
    ]
    bad_time = [record(2), record(1)]
    bad_zero = [record(1, dispatch_result="failed", zero_requested_at_ns=1,
                       zero_accepted_at_ns=1)]
    bad_stale = [record(2, sample_result="failed", sample_success_at_ns=1,
                        feedback_age_ns=1, zero_requested_at_ns=1,
                        zero_accepted_at_ns=1, confirmed_stop_at_ns=2,
                        timed_state="confirmed_stop")]
    bad_age = [record(2, feedback_age_ns=9)]
    failures = 0
    errors, _ = validate(good)
    if errors:
        print(f"FAIL valid fixture: {errors}")
        failures += 1
    for name, fixture in (("time rollback", bad_time), ("failed zero accepted", bad_zero),
                          ("stale stop", bad_stale), ("false age", bad_age)):
        errors, _ = validate(fixture)
        if not errors:
            print(f"FAIL {name} was accepted")
            failures += 1
    print(f"bench-log self-test failures = {failures}")
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", nargs="?", help="real bench JSONL file")
    parser.add_argument("--expect", choices=("driver-refusal", "feedback-loss",
                                             "broken-frame", "confirmed-stop"))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return 1 if self_test() else 0
    if not args.log:
        parser.error("provide a real JSONL log or --self-test")
    try:
        records = load(args.log)
        errors, summary = validate(records)
    except (OSError, ValueError) as error:
        print(f"bench log rejected: {error}", file=sys.stderr)
        return 1
    for error in errors:
        print(f"bench log rejected: {error}", file=sys.stderr)
    expected = {"driver-refusal": ("dispatch", "failed"),
                "feedback-loss": ("sample", "failed"),
                "broken-frame": ("dispatch", "blocked_frame"),
                "confirmed-stop": ("timed", "confirmed_stop")}
    if args.expect:
        group, name = expected[args.expect]
        if summary["counts"][group][name] == 0:
            errors.append(f"missing required scenario: {args.expect}")
    if errors:
        return 1
    print(f"bench log contract valid: {summary['records']} records")
    print(f"max feedback age: {summary['max_feedback_age_ns']} ns")
    print("structural validation only; hardware performance is not inferred")
    return 0


if __name__ == "__main__":
    sys.exit(main())
