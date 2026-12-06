# Real-hardware bench acceptance protocol

This protocol covers acceptance that software tests cannot replace. No physical motor, encoder or bench log ships with this repository, so this is a **procedure to execute**, not evidence that acceptance has already happened.

## 1. Minimum bench

- One wheel or joint with an independent encoder.
- A real driver connected to the DONos motion interface.
- A way to independently induce driver refusal, encoder disconnection and reference-object removal.
- A monotonic clock shared by commands and samples.
- Emergency stop, current limiting and mechanical guarding; initial tests must be attended.

Never substitute commanded values for encoder measurements. Driver acceptance is not physical motion, and accepted zero velocity is not physical rest.

## 2. Log format

Emit one JSON object per execution opportunity. Velocities and positions are Q32.32 integers and times are integer nanoseconds on one shared monotonic timeline.

Required fields:

```text
timestamp_ns, command_sequence,
command_linear_q, command_angular_q,
dispatch_result, dispatch_at_ns,
sample_result, sample_attempt_at_ns, sample_success_at_ns,
measured_linear_q, measured_angular_q, measured_position_q,
frame_wire, feedback_age_ns
```

`dispatch_result`: `pending / accepted / failed / blocked_frame / no_callback / blocked_timed`.

`sample_result`: `untried / ok / failed / no_callback`.

Timed motion also records:

```text
timed_state, requested_at_ns, started_at_ns, deadline_ns,
expired_at_ns, zero_requested_at_ns, zero_accepted_at_ns,
stop_since_ns, confirmed_stop_at_ns, stop_max_sample_age_ns
```

Stop confirmation requires a zero request, driver acceptance of zero, and independent feedback that remains within the allowed age and stop threshold for the required hold. Never edit a rejected log to manufacture a pass; fix the underlying defect.

## 3. Scenarios and pass conditions

| Scenario | Action | Required observation |
|---|---|---|
| Normal motion | Run both directions for known intervals | Encoder position changes independently of the command |
| Stall | Restrain motion under guarded conditions | Driver may accept, while the monitor reports command/measured drift |
| Driver refusal | Make `set_velocity` return failure | `FAILED` and `MON_E_DISPATCH`, never misreported as stall or rest |
| Encoder loss | Keep the driver online and disconnect feedback | Historical value retained but feedback invalid, `MON_E_FEEDBACK`, corrective commands stop |
| Broken frame | Keep the direct parent online and remove an ancestor | Old-frame dispatch blocked, independent sampling continues, frame fault visible |
| Hot plug | Replace the device and reuse its slot | No inherited feedback validity or old timed task |
| Timed stop | Run a timed task to expiry | Expiry, zero request, acceptance and feedback-confirmed stop have separate times and measured latency |

Structural checks:

```sh
python3 tools/bench_log.py bench.jsonl --expect driver-refusal
python3 tools/bench_log.py bench.jsonl --expect feedback-loss
python3 tools/bench_log.py bench.jsonl --expect broken-frame
python3 tools/bench_log.py bench.jsonl --expect confirmed-stop
```

The validator checks structure and the presence of the named scenario only. Normal motion, stall, hot plug, measurement accuracy and stopping latency require bench records and human review; `--expect` does not infer them.

## 4. Endurance and stopping latency

- Complete one hour of continuous operation, then eight hours.
- At least 1000 hot-plug cycles, 100000 command switches, and 1000 feedback and driver-failure recoveries each.
- Check for handle resurrection, sequence wrap, feedback-time regression, task inheritance across devices, memory growth and unreported faults.
- Cover normal timed stop, refused zero, feedback loss and recovery, missed cycles and task replacement.
- Report p50/p99/max for expiry-to-zero-request, zero-request-to-driver-acceptance, and acceptance-to-feedback-confirmed-stop using the real bench clock.

The host soak test `build/host/test_soak.exe` covers 200000 command switches and 4000 hot-plug cycles; it is not a substitute for these hardware hours.

## 5. Release threshold

Claim bench acceptance only for identified hardware at identified conditions, with reviewable logs, hardware model, firmware commit, wiring/parameters, scenarios, faults and outcomes. Never generalise this to “all hardware works” or “safe unattended operation”. Leave unexecuted items explicitly unverified.
