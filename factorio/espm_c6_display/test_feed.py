#!/usr/bin/env python3
import json
import os
import pty
import select
import tempfile
import time
import unittest

import feed


class CurrentRateTest(unittest.TestCase):
    def write_sample(self, payload):
        fd, path = tempfile.mkstemp(prefix="science-", suffix=".json")
        self.addCleanup(lambda: os.path.exists(path) and os.unlink(path))
        os.write(fd, json.dumps(payload).encode())
        os.close(fd)
        return path

    def test_reads_numeric_rate_from_fresh_snapshot(self):
        path = self.write_sample({"rate": 249618.8})
        self.assertEqual(feed.current_rate(path), 249618.8)

    def test_rejects_stale_snapshot(self):
        path = self.write_sample({"rate": 10.0})
        old = time.time() - feed.STALE_AFTER_SECONDS - 1
        os.utime(path, (old, old))
        self.assertIsNone(feed.current_rate(path))

    def test_rejects_missing_or_nonnumeric_rate(self):
        self.assertIsNone(feed.current_rate("/definitely/missing/oblivion-science.json"))
        path = self.write_sample({"rate": "249618.8"})
        self.assertIsNone(feed.current_rate(path))


class SerialSinkTest(unittest.TestCase):
    def test_drains_complete_lines_and_keeps_partial(self):
        master, slave = pty.openpty()
        try:
            sink = feed.SerialSink(os.ttyname(slave))
            os.write(master, b"imu ok\r\nrotation 3 ax")
            self.assertEqual(sink.drain(), [b"imu ok"])
            os.write(master, b" 1.0\n")
            self.assertEqual(sink.drain(), [b"rotation 3 ax 1.0"])
            sink.close()
        finally:
            os.close(master)
            os.close(slave)

    def test_writes_complete_payload_to_tty(self):
        master, slave = pty.openpty()
        try:
            sink = feed.SerialSink(os.ttyname(slave))
            sink.write(b"249618.8\n")
            sink.close()
            ready, _, _ = select.select([master], [], [], 1.0)
            self.assertTrue(ready)
            data = os.read(master, 4096)
            self.assertIn(b"249618.8", data)
        finally:
            os.close(master)
            os.close(slave)


if __name__ == "__main__":
    unittest.main()
