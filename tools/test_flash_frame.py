#!/usr/bin/env python3
"""flash_frame.py must not call a stand done when a board does not answer. Without hardware.

    python tools/test_flash_frame.py
"""
import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).parent))
import flash_frame  # noqa: E402

LED = "esp32_UC2_canopen_slave_led_release.bin"
NEW, OLD = ("new", LED), ("old", LED)


class LastCheck(unittest.TestCase):
    def flash(self, *scans, other="new"):
        """What the program says after it flashed node 30; scans: what the bus scans find, one after the other.
        The images are in the second of two folders, as from GitHub; other: the version of the first."""
        with tempfile.TemporaryDirectory() as empty, tempfile.TemporaryDirectory() as folder:
            Path(empty, "version.json").write_text(json.dumps({"version": other, "files": {}}))
            Path(folder, LED).write_bytes(b"image")
            Path(folder, "version.json").write_text(json.dumps(
                {"version": "new", "files": {LED: {"sha256": hashlib.sha256(b"image").hexdigest()}}}))
            with mock.patch.object(flash_frame, "Master") as master, \
                    mock.patch.object(flash_frame, "flash_through", return_value=True), \
                    mock.patch.object(flash_frame, "port_users", return_value=[]), \
                    mock.patch.object(flash_frame.time, "sleep"), mock.patch("builtins.print"), \
                    mock.patch.object(sys, "argv", ["", empty, folder, "--port", "x", "--no-master", "--nodes", "30"]):
                master.return_value.version.return_value = "new"
                master.return_value.nodes.side_effect = scans
                try:
                    flash_frame.main()
                except SystemExit as e:
                    return e.code

    def test_every_board_runs_it(self):
        self.assertIsNone(self.flash({30: OLD}, {30: NEW}, {30: NEW}))

    def test_folders_of_two_builds_are_not_mixed(self):
        self.assertEqual(self.flash({30: OLD}, other="old"), "the folders are of different builds: ['new', 'old']")

    def test_a_board_that_was_there_must_answer(self):
        self.assertEqual(self.flash({30: OLD, 31: NEW}, {30: NEW}, {}), "not on new: {30: 'no answer', 31: 'no answer'}")

    def test_a_board_that_was_left_out_is_named(self):
        self.assertEqual(self.flash({30: OLD, 31: OLD}, {30: NEW}, {30: NEW, 31: OLD}), "not on new: {31: 'old'}")


if __name__ == "__main__":
    unittest.main()
