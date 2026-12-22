# SPDX-License-Identifier: MIT
"""Interpret S75 USB reports without inferring host activity from reset alone."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/ramboot/s75-usb"))
from s75_usb import preloader_path, summarize_result  # noqa: E402


REPORT = (b"S75 RESULT start=1 supply=11 cfg=3 pin=500 power=0000000000001111 "
          b"lines=888888888888b111 events=8 reset=1 setup=ffff addressed=0 configured=0 detach=1")


class UsbProbe(unittest.TestCase):
    def test_loader_directory_or_file(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "preloader-siemens-pmb8876.bin"
            with self.assertRaises(SystemExit):
                preloader_path(folder)
            path.write_bytes(b"test fixture")
            self.assertEqual(preloader_path(folder), path.resolve())
            self.assertEqual(preloader_path(str(path)), path.resolve())

    def test_reject_flasher_profile_before_uart(self):
        with tempfile.TemporaryDirectory() as folder:
            for name in ("phone.vkd", "renamed.bin"):
                path = Path(folder) / name
                path.write_bytes(b"[PhoneCommonInfo]\n")
                with self.assertRaisesRegex(SystemExit, "V_KLay"):
                    preloader_path(str(path))

    def test_reset_with_transient_j(self):
        self.assertIn("SE0) in all 3 intervals", summarize_result(REPORT))

    def test_no_steady_power(self):
        short = REPORT.replace(b"1111 ", b"0001 ")
        self.assertIn("too briefly", summarize_result(short))
        self.assertIn("No USB power", summarize_result(REPORT.replace(b"1111 ", b"0000 ")))

    def test_no_powered_se0_diagnosis_on_j(self):
        self.assertNotIn("SE0", summarize_result(REPORT.replace(b"b111", b"b222")))

    def test_progress_takes_precedence(self):
        self.assertIn("saw a SETUP", summarize_result(REPORT.replace(b"events=8", b"events=28")))
        self.assertIn("assigned an address", summarize_result(REPORT.replace(b"addressed=0", b"addressed=1")))
        self.assertIn("reached USB configuration", summarize_result(REPORT.replace(b"configured=0", b"configured=1")))

    def test_incomplete_reply(self):
        self.assertIn("Incomplete", summarize_result(REPORT[:65]))
        self.assertIn("Incomplete", summarize_result(REPORT.replace(b"events=8", b"events=?")))
