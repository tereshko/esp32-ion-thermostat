"""Known-bug tests for the repository tools (capture client, PTY
scenario fixtures). Each test states the CORRECT behavior for an
open finding in docs/FIRMWARE-REVIEW-2026-12-10.md and is marked
expectedFailure; unittest reports an "unexpected success" (and a
non-zero exit) once a finding is fixed — then drop the decorator
and move the test next to the code it covers.

Stdlib only; no network, no hardware, no PTY.
"""

import builtins
import errno
import importlib.util
import io
import json
import os
import re
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


capture = load_module("capture", os.path.join(REPO, "tools", "capture.py"))


class FakeSocket:
    """recv() hands out the scripted chunks; an exception instance in
    the script is raised instead of returned."""

    def __init__(self, chunks):
        self.chunks = list(chunks)

    def settimeout(self, _):
        pass

    def recv(self, _):
        item = self.chunks.pop(0)
        if isinstance(item, BaseException):
            raise item
        return item


class RetriedAfterDiskError(Exception):
    pass


class CaptureClientKnownBugs(unittest.TestCase):
    def run_capture(self, sockets, sleep=lambda _: None):
        conns = iter(sockets)
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(capture.socket, "create_connection",
                                  side_effect=lambda *a, **k: next(conns)), \
                mock.patch.object(capture.time, "sleep", side_effect=sleep), \
                mock.patch.object(sys, "argv", ["capture.py", "kb"]), \
                mock.patch.object(sys, "stdout", io.StringIO()):
            cwd = os.getcwd()
            os.chdir(tmp)
            try:
                capture.main()
                (name,) = os.listdir(tmp)
                with open(name, "rb") as f:
                    return f.read()
            finally:
                os.chdir(cwd)

    @unittest.expectedFailure
    def test_C1_reconnect_after_partial_line_keeps_every_line_valid(self):
        # The stream drops mid-line; after the reconnect the next
        # complete record must still be its own valid JSONL line.
        data = self.run_capture([
            FakeSocket([b'{"seq":1}\n{"seq":', b""]),
            FakeSocket([b'{"seq":3}\n', KeyboardInterrupt()]),
        ])
        lines = [ln for ln in data.split(b"\n") if ln]
        parsed = []
        for ln in lines:
            try:
                parsed.append(json.loads(ln))
            except ValueError:
                parsed.append(None)
        self.assertIn({"seq": 3}, parsed)
        self.assertNotIn(None, parsed, f"corrupt JSONL line in {data!r}")

    @unittest.expectedFailure
    def test_C1_disk_write_error_is_not_retried_as_network_error(self):
        # ENOSPC on the capture file is a local, persistent failure;
        # reconnecting every 3 s silently loses the session.
        class FullDisk(io.RawIOBase):
            def write(self, _):
                raise OSError(errno.ENOSPC, "No space left on device")

        real_open = builtins.open

        def fake_open(path, mode="r", *a, **k):
            if "w" in mode and str(path).startswith("kb-"):
                return FullDisk()
            return real_open(path, mode, *a, **k)

        def sleep(_):
            raise RetriedAfterDiskError()

        conns = iter([FakeSocket([b'{"seq":1}\n'])])
        with mock.patch.object(capture.socket, "create_connection",
                               side_effect=lambda *a, **k: next(conns)), \
                mock.patch.object(capture.time, "sleep", side_effect=sleep), \
                mock.patch.object(sys, "argv", ["capture.py", "kb"]), \
                mock.patch.object(sys, "stdout", io.StringIO()), \
                mock.patch("builtins.open", fake_open):
            with self.assertRaises(OSError) as ctx:
                capture.main()
        self.assertEqual(ctx.exception.errno, errno.ENOSPC)


def c_array(header_text, name):
    m = re.search(r"\b%s\[\]\s*=\s*\{([^}]*)\}" % re.escape(name), header_text)
    if not m:
        raise AssertionError(f"{name} not found in vectors.h")
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", m.group(1)))


class PtyFixtureKnownBugs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.host = load_module("run_host_tests",
                               os.path.join(REPO, "tests", "host", "run_host_tests.py"))
        with open(os.path.join(REPO, "tests", "vectors", "vectors.h")) as f:
            cls.vectors = f.read()

    def test_sysctrl_fixture_matches_its_cited_capture(self):
        # Guard for the half that is right today (4605).
        self.assertEqual(self.host.SYSCTRL_ROW_INITIAL,
                         c_array(self.vectors, "kRow4605_Original"))

    @unittest.expectedFailure
    def test_T2_comfort_fixture_matches_its_cited_capture(self):
        # COMFORT_ROW cites traces/400a-test-20261030-145554.jsonl,
        # but its manual slot is 72/83 (the 2026-11-30 Heat dump),
        # not the 71/76 of the cited 2026-10-30 reply.
        self.assertEqual(self.host.COMFORT_ROW,
                         c_array(self.vectors, "kRow400A_20261030"))


if __name__ == "__main__":
    unittest.main()
