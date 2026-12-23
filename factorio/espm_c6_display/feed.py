#!/usr/bin/env python3
import errno
import json
import os
import sys
import time

POLL_SECONDS = 1.0
STALE_AFTER_SECONDS = 5.0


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


def current_rate(path):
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
    rate = sample.get("rate")
    if isinstance(rate, (int, float)) and not isinstance(rate, bool):
        return float(rate)
    return None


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

        rate = current_rate(path)
        state = "live" if rate is not None else "stale"
        if state != last_state:
            print(f"science snapshot {state}: {path}", flush=True)
            last_state = state

        if rate is not None:
            payload = f"{rate:.1f}\n".encode("ascii")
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
