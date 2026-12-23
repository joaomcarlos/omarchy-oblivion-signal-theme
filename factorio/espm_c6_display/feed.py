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

    def close(self):
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
            self.fd = None

    def write(self, payload):
        if self.fd is None:
            self.fd = os.open(self.path, os.O_WRONLY | os.O_NOCTTY | os.O_NONBLOCK)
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
