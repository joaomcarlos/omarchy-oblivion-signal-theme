#!/usr/bin/env python3
import errno
import json
import os
import re
import sys
import time

POLL_SECONDS = 1.0
STALE_AFTER_SECONDS = 5.0

# Same order as PACK_COLOR in scene.hpp.
PACKS = (
    "automation", "logistic", "military", "chemical", "production", "utility",
    "space", "metallurgic", "electromagnetic", "agricultural", "cryogenic", "promethium",
)


def snapshot_path():
    runtime = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
    return os.path.join(runtime, "oblivion-science.json")


class SerialSink:
    def __init__(self, path):
        self.path = path
        self.fd = None
        self.rx = bytearray()

    def close(self):
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
            self.fd = None
        self.rx.clear()

    def ensure_open(self):
        if self.fd is None:
            self.fd = os.open(self.path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)

    def write(self, payload):
        self.ensure_open()
        view = memoryview(payload)
        while view:
            try:
                written = os.write(self.fd, view)
            except OSError:
                self.close()
                raise
            if written == 0:
                self.close()
                raise BlockingIOError(errno.EAGAIN, "serial write made no progress", self.path)
            view = view[written:]

    def drain(self):
        self.ensure_open()
        lines = []
        while True:
            try:
                chunk = os.read(self.fd, 4096)
            except BlockingIOError:
                break
            except OSError:
                self.close()
                raise
            if not chunk:
                break
            self.rx.extend(chunk)
            while True:
                try:
                    end = self.rx.index(10)
                except ValueError:
                    break
                line = bytes(self.rx[:end]).rstrip(b"\r")
                del self.rx[: end + 1]
                if line:
                    lines.append(line)
            if len(self.rx) > 4096:
                self.rx.clear()
        return lines


def number(value):
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return float(value)
    return None


def current_line(path):
    """The snapshot as `rate|progress|tech|pack,pack,...`, or None without a fresh rate."""
    try:
        stat = os.stat(path)
    except OSError:
        return None
    if time.time() - stat.st_mtime > STALE_AFTER_SECONDS:
        return None
    try:
        with open(path, "rb") as handle:
            sample = json.load(handle)
    except (OSError, ValueError):
        return None
    if not isinstance(sample, dict):
        return None
    rate = number(sample.get("rate"))
    if rate is None:
        return None
    progress = number(sample.get("prog")) or 0.0
    tech = re.sub(r"[^a-z0-9-]", "", str(sample.get("tech") or "").lower())[:47]
    spm = sample.get("spm")
    if not isinstance(spm, dict):
        spm = {}
    packs = ",".join(f"{number(spm.get(f'{name}-science-pack')) or 0.0:.0f}" for name in PACKS)
    return f"{rate:.1f}|{progress:.1f}|{tech}|{packs}\n".encode("ascii")


def main():
    if len(sys.argv) < 2 or len(sys.argv) > 3:
        print(f"usage: {sys.argv[0]} SERIAL_PORT [SNAPSHOT_JSON]", file=sys.stderr)
        return 2

    sink = SerialSink(sys.argv[1])
    path = sys.argv[2] if len(sys.argv) == 3 else snapshot_path()
    last_error = None
    last_state = None

    while True:
        try:
            for line in sink.drain():
                print(f"device: {line.decode('ascii', 'replace')}", flush=True)
        except OSError as exc:
            message = str(exc)
            if message != last_error:
                print(f"serial read failed on {sink.path}: {message}", flush=True)
                last_error = message

        payload = current_line(path)
        state = "live" if payload is not None else "stale"
        if state != last_state:
            print(f"science snapshot {state}: {path}", flush=True)
            last_state = state

        if payload is not None:
            try:
                sink.write(payload)
                if last_error is not None:
                    print(f"serial recovered: {sink.path}", flush=True)
                    last_error = None
            except OSError as exc:
                message = str(exc)
                if message != last_error:
                    print(f"serial write failed on {sink.path}: {message}", flush=True)
                    last_error = message

        time.sleep(POLL_SECONDS)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        raise SystemExit(0)
