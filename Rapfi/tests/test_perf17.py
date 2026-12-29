"""Test perf stat control replies without requiring access to hardware counters."""

import os
import unittest

from perf17 import wait_for_ack


class ControlTests(unittest.TestCase):
    def replies(self, data):
        reader, writer = os.pipe()
        stream = os.fdopen(reader, "rb", buffering=0)
        self.addCleanup(stream.close)
        with os.fdopen(writer, "wb") as output:
            output.write(data)
        return stream

    def test_wait_for_ack_plain_acceptsBoth(self):
        stream = self.replies(b"ack\nack\n")
        wait_for_ack(stream)
        wait_for_ack(stream)
        self.assertEqual(stream.read(), b"")

    def test_wait_for_ack_nulTerminated_acceptsBoth(self):
        stream = self.replies(b"ack\n\0ack\n\0")
        wait_for_ack(stream)
        wait_for_ack(stream)
        self.assertIn(stream.read(), (b"", b"\0"))

    def test_wait_for_ack_invalid_rejects(self):
        stream = self.replies(b"nack\n")
        with self.assertRaises(RuntimeError):
            wait_for_ack(stream)


if __name__ == "__main__":
    unittest.main()
