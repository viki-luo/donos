#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""External-brain acceptance driver for DONos serial links.

Two transports, identical protocol assertions:

- QEMU (default): starts QEMU with a TCP serial backend;
- --serial-port COM5 (or /dev/ttyUSB0): talks to a real board over a
  physical UART for the bench plan (docs/hardware-bench.md, B-02+).

Either way the driver submits one position task, closes the connection,
reconnects only to query completion, then checks duplicate and
partial-frame behaviour. Python standard library only.
"""
import argparse
import os
import queue
import re
import select
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

VER = 1
REQ_TASK = 0x01
REQ_QUERY = 0x02
REQ_CANCEL = 0x03
RSP_ACCEPT = 0x81
RSP_REJECT = 0x82
RSP_STATUS = 0x83
HEXLINE = re.compile(rb"^[0-9a-f]+$")


def q_milli(value):
    """Decimal thousandths to signed Q32.32, rounded to nearest."""
    return (int(value) * (1 << 32) + 500) // 1000


def frame(kind, seq, payload=b""):
    if len(payload) > 32:
        raise ValueError("payload too large")
    body = bytes((VER, kind, seq & 0xFF, len(payload))) + payload
    checksum = sum(body) & 0xFFFF
    return body + struct.pack("<H", checksum)


def task_frame(request, target, tolerance, rate, period_ns, seq=1):
    payload = struct.pack("<IqqqI", request, target, tolerance, rate,
                          period_ns)
    return frame(REQ_TASK, seq, payload)


def parse_receipt(line):
    line = line.strip()
    if len(line) < 12 or len(line) % 2 or not HEXLINE.fullmatch(line):
        return None
    try:
        data = bytes.fromhex(line.decode("ascii"))
    except ValueError:
        return None
    if len(data) < 6 or data[0] != VER:
        return None
    size = 4 + data[3] + 2
    if len(data) != size or data[1] not in (RSP_ACCEPT, RSP_REJECT, RSP_STATUS):
        return None
    if (sum(data[:-2]) & 0xFFFF) != struct.unpack("<H", data[-2:])[0]:
        return None
    return data[1], data[2], data[4:-2]


class Session:
    """QEMU transport: a TCP serial server served by a spawned QEMU."""

    def __init__(self, host, port, log):
        self.host = host
        self.port = port
        self.log = log
        self.sock = None
        self.buffer = b""

    def connect(self, timeout=10):
        deadline = time.monotonic() + timeout
        while True:
            try:
                self.sock = socket.create_connection((self.host, self.port),
                                                     timeout=1)
                self.sock.setblocking(False)
                self.buffer = b""
                return
            except OSError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.1)

    def close(self):
        if self.sock is not None:
            self.sock.close()
            self.sock = None
        self.buffer = b""

    def send(self, data):
        self.sock.sendall(data)

    def lines(self, timeout=0.25):
        if self.sock is None:
            return []
        ready, _, _ = select.select([self.sock], [], [], timeout)
        if not ready:
            return []
        try:
            chunk = self.sock.recv(65536)
        except BlockingIOError:
            return []
        if not chunk:
            raise ConnectionError("QEMU closed the serial connection")
        self.log.write(chunk)
        self.log.flush()
        self.buffer += chunk
        out = []
        while b"\n" in self.buffer:
            line, self.buffer = self.buffer.split(b"\n", 1)
            out.append(line)
        return out

    def wait_live(self, timeout):
        deadline = time.monotonic() + timeout
        pending = b""
        while time.monotonic() < deadline:
            for line in self.lines(min(0.5, deadline - time.monotonic())):
                pending += line + b"\n"
                if b"--- live:" in pending:
                    return
        raise TimeoutError("DONos did not reach the live loop")

    def receipt(self, wanted, timeout=15, allow_reject=False):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for line in self.lines(min(0.5, deadline - time.monotonic())):
                parsed = parse_receipt(line)
                if parsed is None:
                    continue
                kind, seq, payload = parsed
                if kind == RSP_REJECT:
                    if wanted == RSP_REJECT:
                        return seq, payload
                    if allow_reject:
                        continue
                    raise RuntimeError(f"DONos rejected frame: {payload.hex()}")
                if kind == wanted:
                    return seq, payload
        raise TimeoutError(f"no receipt 0x{wanted:02x}")


class SerialSession:
    """Real-UART transport for the bench (docs/hardware-bench.md B-02+).

    Baud rate is configured through the OS tooling (`mode` on Windows,
    `stty` on POSIX) so the script stays standard-library only. A reader
    thread pushes bytes into a queue so `lines()` can poll with a timeout
    exactly like the TCP transport. close() during a blocked read leaks the
    daemon thread (acceptable for an acceptance tool; the process exits
    with it).
    """

    def __init__(self, port, baud, log):
        self.port = port
        self.baud = baud
        self.log = log
        self.fd = None
        self.buffer = b""
        self.q = None
        self.stop = None
        self.reader = None

    def _device_name(self):
        # Windows open() needs \\\\.\\COM10 and above.
        if os.name == "nt" and re.fullmatch(r"COM\d+", self.port):
            n = int(self.port[3:])
            if n >= 10:
                return "\\\\.\\" + self.port
        return self.port

    def connect(self, timeout=10):
        if os.name == "nt":
            subprocess.run(["cmd", "/c", "mode", self.port + ":",
                            f"BAUD={self.baud}", "PARITY=N", "DATA=8",
                            "STOP=1", "to=off", "xon=off"],
                           capture_output=True, timeout=timeout)
        else:
            subprocess.run(["stty", "-F", self.port, str(self.baud),
                            "cs8", "-cstopb", "-parenb", "raw", "-echo"],
                           capture_output=True, timeout=timeout)
        self.fd = open(self._device_name(), "r+b", buffering=0)
        self.buffer = b""
        self.stop = threading.Event()
        self.q = queue.Queue()
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _read_loop(self):
        while not self.stop.is_set():
            try:
                chunk = self.fd.read(64)
            except OSError:
                break
            if not chunk:
                break
            self.q.put(chunk)

    def close(self):
        self.stop.set()
        if self.fd is not None:
            try:
                self.fd.close()
            except OSError:
                pass
            self.fd = None
        self.buffer = b""

    def send(self, data):
        self.fd.write(data)
        self.fd.flush()

    def lines(self, timeout=0.25):
        if self.fd is None:
            return []
        try:
            chunk = self.q.get(timeout=timeout)
        except queue.Empty:
            return []
        self.log.write(chunk)
        self.log.flush()
        self.buffer += chunk
        while True:
            try:
                more = self.q.get_nowait()
            except queue.Empty:
                break
            self.log.write(more)
            self.buffer += more
        out = []
        while b"\n" in self.buffer:
            line, self.buffer = self.buffer.split(b"\n", 1)
            out.append(line)
        return out

    def wait_live(self, timeout):
        deadline = time.monotonic() + timeout
        pending = b""
        while time.monotonic() < deadline:
            for line in self.lines(min(0.5, deadline - time.monotonic())):
                pending += line + b"\n"
                if b"--- live:" in pending:
                    return
        raise TimeoutError("DONos did not reach the live loop")

    def receipt(self, wanted, timeout=15, allow_reject=False):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            for line in self.lines(min(0.5, deadline - time.monotonic())):
                parsed = parse_receipt(line)
                if parsed is None:
                    continue
                kind, seq, payload = parsed
                if kind == RSP_REJECT:
                    if wanted == RSP_REJECT:
                        return seq, payload
                    if allow_reject:
                        continue
                    raise RuntimeError(f"DONos rejected frame: {payload.hex()}")
                if kind == wanted:
                    return seq, payload
        raise TimeoutError(f"no receipt 0x{wanted:02x}")


def qemu_command(args):
    qemu = args.qemu
    if qemu is None:
        candidate = Path(rf"C:\msys64\ucrt64\bin\qemu-system-{args.arch}.exe")
        qemu = str(candidate) if candidate.exists() else f"qemu-system-{args.arch}"
    # wait=on：QEMU 等首个客户端接入再启动 guest。发布镜像没有自检/基准
    # 阶段，启动极快；wait=off 时启动输出会在客户端接入前被 TCP chardev
    # 丢弃，脚本随后 wait_live 永远等不到 live 横幅（实测两架构皆空日志）。
    serial = f"tcp:127.0.0.1:{args.port},server=on,wait=on"
    cmd = [qemu, "-display", "none", "-serial", serial,
           "-icount", "shift=0,align=off,sleep=off",
           "-kernel", str(args.kernel)]
    if args.arch == "riscv64":
        cmd[1:1] = ["-machine", "virt", "-bios", "default", "-m", "256M"]
    else:
        cmd[1:1] = ["-machine", "pc", "-m", "128M", "-cpu", "max"]
    return cmd


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("x86_64", "riscv64"),
                        default="x86_64")
    parser.add_argument("--kernel", type=Path)
    parser.add_argument("--qemu")
    parser.add_argument("--port", type=int, default=45454)
    parser.add_argument("--serial-port",
                        help="real UART device (COM5, /dev/ttyUSB0); "
                             "skips QEMU and uses the physical serial link")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--request", type=int, default=7)
    parser.add_argument("--target-mm", type=int, default=1000)
    parser.add_argument("--tolerance-mm", type=int, default=10)
    parser.add_argument("--rate-mm-s", type=int, default=1000)
    parser.add_argument("--period-ms", type=int, default=5)
    parser.add_argument("--startup-timeout", type=float, default=180)
    parser.add_argument("--task-timeout", type=float, default=90)
    parser.add_argument("--log", type=Path)
    args = parser.parse_args()
    if args.kernel is None:
        args.kernel = Path("build") / args.arch / "selftest" / "donos.bin"
    if args.log is None:
        args.log = Path("build") / f"brainlink-{args.arch}-serial.log"
    args.log.parent.mkdir(parents=True, exist_ok=True)

    proc = None
    session = None
    try:
        with args.log.open("wb", buffering=0) as log:
            if args.serial_port:
                session = SerialSession(args.serial_port, args.baud, log)
            else:
                proc = subprocess.Popen(qemu_command(args),
                                        stdout=subprocess.DEVNULL,
                                        stderr=subprocess.DEVNULL)
                session = Session("127.0.0.1", args.port, log)
            session.connect(timeout=15)
            session.wait_live(args.startup_timeout)

            period_ns = args.period_ms * 1_000_000
            outgoing = task_frame(args.request, q_milli(args.target_mm),
                                  q_milli(args.tolerance_mm),
                                  q_milli(args.rate_mm_s), period_ns)
            session.send(outgoing)
            _, accepted = session.receipt(RSP_ACCEPT)
            if struct.unpack("<I", accepted)[0] != args.request:
                raise RuntimeError("accepted request id mismatch")
            print(f"OK {args.arch}: external task {args.request} accepted")
            session.close()
            print(f"OK {args.arch}: external brain disconnected")

            session.connect(timeout=10)
            deadline = time.monotonic() + args.task_timeout
            while True:
                if time.monotonic() >= deadline:
                    raise TimeoutError("task did not complete after disconnect")
                session.send(frame(REQ_QUERY, 9))
                _, status = session.receipt(RSP_STATUS, timeout=5)
                if struct.unpack("<I", status[:4])[0] == args.request and status[4]:
                    if not status[7]:
                        raise RuntimeError(
                            "task reported done without stop confirmation")
                    break
                time.sleep(0.1)
            print(f"OK {args.arch}: task completed after brain disconnect")

            # A lost receipt followed by a retry must not run the leg again.
            session.send(outgoing)
            session.receipt(RSP_ACCEPT)
            session.send(frame(REQ_QUERY, 10))
            _, status = session.receipt(RSP_STATUS)
            if not status[4] or not status[5]:
                raise RuntimeError("duplicate request restarted motion")
            print(f"OK {args.arch}: duplicate request did not restart task")

            # A partial new request followed by a disconnect must not commit.
            # Do not keep the partial frame alive with queries: first wait for
            # the kernel's bounded RX-timeout receipt, then query fresh state.
            session.send(outgoing[:11])
            session.close()
            session.connect(timeout=10)
            session.receipt(RSP_REJECT, timeout=30, allow_reject=True)
            session.send(frame(REQ_QUERY, 11))
            _, status = session.receipt(RSP_STATUS, timeout=10)
            if not status[4]:
                raise RuntimeError("partial frame changed task state")
            print(f"OK {args.arch}: partial frame was never accepted")

            # Deterministic CANCEL phase. Two CI-hostile facts shape it:
            # (a) QEMU's 16550 FIFO has no flow control - a frame sent in a
            #     burst while the guest sits in WFI can be silently dropped;
            # (b) under icount the guest runs faster than the host, so any
            #     host-time deadline can be outlived by the away task.
            # Therefore: the wait is bounded by the TASK OUTCOME (done vs
            # cancelled), the CANCEL is re-sent periodically (idempotent),
            # and a lost race retries with the position from the FINAL
            # status, aiming 2 m away in the reversed direction.
            cancel_ok = False
            status = None
            direction = -1
            for attempt in range(3):
                rid = args.request + 1 + attempt
                session.send(frame(REQ_QUERY, 13))
                _, status = session.receipt(RSP_STATUS, timeout=5)
                pos_m = struct.unpack("<i", status[12:16])[0]
                away_q = (pos_m + 2 * direction) << 32
                session.send(task_frame(rid, away_q,
                                        q_milli(args.tolerance_mm),
                                        q_milli(args.rate_mm_s), period_ns))
                session.receipt(RSP_ACCEPT)
                session.send(frame(REQ_CANCEL, 12))
                session.receipt(RSP_ACCEPT)
                # Outcome-bounded wait: CANCEL re-sent every 5 polls
                # (idempotent - re-latches a dropped frame; a no-op once
                # latched). Only done (lost race) or the cancel latch ends
                # the wait.
                polls = 0
                while True:
                    polls += 1
                    session.send(frame(REQ_QUERY, 13))
                    _, status = session.receipt(RSP_STATUS, timeout=5)
                    rid_seen = struct.unpack("<I", status[:4])[0]
                    if rid_seen != rid:
                        # stale or a dropped away frame: re-send both
                        session.send(task_frame(rid, away_q,
                                                q_milli(args.tolerance_mm),
                                                q_milli(args.rate_mm_s),
                                                period_ns))
                        session.send(frame(REQ_CANCEL, 12))
                        time.sleep(0.1)
                        continue
                    if status[4]:
                        break                       # lost race
                    if status[11] and status[7]:
                        cancel_ok = True            # latched
                        break
                    if polls % 5 == 0:
                        session.send(frame(REQ_CANCEL, 12))
                    time.sleep(0.1)
                if cancel_ok and not status[4]:
                    break
                direction = -direction              # lost race: re-aim
            if not cancel_ok:
                raise RuntimeError(
                    "cancel never latched (lost race 3x)")
            if status[4]:
                raise RuntimeError("cancelled task reported done")
            print(f"OK {args.arch}: cancel latched cancelled+confirmed, "
                  f"never done")

            # A fresh task toward the original target: accepted immediately
            # (the axis was released once the cancel was confirmed), the
            # cancelled bit cleared, and completed with a stop confirmation.
            # One resend covers a dropped TASK frame.
            fresh_id = args.request + 4
            fresh = task_frame(fresh_id, q_milli(args.target_mm),
                               q_milli(args.tolerance_mm),
                               q_milli(args.rate_mm_s), period_ns)
            session.send(fresh)
            session.receipt(RSP_ACCEPT)
            resent = False
            deadline = time.monotonic() + args.task_timeout
            while True:
                if time.monotonic() >= deadline:
                    raise TimeoutError("post-cancel task did not complete")
                session.send(frame(REQ_QUERY, 14))
                _, status = session.receipt(RSP_STATUS, timeout=5)
                rid_seen = struct.unpack("<I", status[:4])[0]
                if rid_seen != fresh_id:
                    if not resent:
                        resent = True
                        session.send(fresh)
                    time.sleep(0.1)
                    continue
                if status[11]:
                    raise RuntimeError("post-cancel task stayed cancelled")
                if status[4]:
                    break
                time.sleep(0.1)
            if not status[7]:
                raise RuntimeError(
                    "post-cancel task done without stop confirmation")
            print(f"OK {args.arch}: fresh task after cancel completed")
            session.close()
            return 0
    finally:
        if session is not None:
            session.close()
        if proc is not None and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        print(f"FAIL brain-link acceptance: {exc}", file=sys.stderr)
        sys.exit(1)
