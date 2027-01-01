# SPDX-License-Identifier: MIT
"""lib/tags against the fixtures of test/fixtures/media/gen.py, under ASan and UBSan.

Run by ctest (media.tags), which sets TAGDUMP, TAGFUZZ and FW89_MEDIA_WORK.
"""

import json
import os
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = Path(os.environ.get("FW89_ROOT", HERE.parents[2]))
WORK = Path(os.environ.get("FW89_MEDIA_WORK", ROOT / "build" / "host-tests" / "media"))
GEN = ROOT / "test" / "fixtures" / "media" / "gen.py"
SANITIZER_MARKS = ("AddressSanitizer", "LeakSanitizer", "runtime error:")


def tolerant(key):
    return key in ("duration_ms", "bitrate")


class TagFixtures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tagdump = os.environ.get("TAGDUMP")
        if not cls.tagdump:
            raise unittest.SkipTest("TAGDUMP not set (run through ctest)")
        cls.dir = WORK / "tags"
        shutil.rmtree(cls.dir, ignore_errors=True)
        subprocess.run([sys.executable, str(GEN), "tags", str(cls.dir)], check=True)
        cls.entries = json.loads((cls.dir / "expected.json").read_text(encoding="utf-8"))

    def dump(self, name, options, picture=None):
        cmd = [self.tagdump]
        if "legacy" in options:
            cmd += ["--legacy", options["legacy"]]
        if picture:
            cmd += ["--picture", str(picture)]
        cmd.append(str(self.dir / name))
        p = subprocess.run(cmd, capture_output=True, timeout=60)
        err = p.stderr.decode("utf-8", "replace")
        for mark in SANITIZER_MARKS:
            self.assertNotIn(mark, err, f"{name}: sanitizer report\n{err}")
        self.assertIn(p.returncode, (0, 2), f"{name}: exit {p.returncode}\n{err}")
        return p.returncode, json.loads(p.stdout.decode("utf-8"))

    def check_entry(self, e):
        code, out = self.dump(e["file"], e["options"])
        for key, want in e["expect"].items():
            got = out[key]
            if key == "tag_types":
                self.assertEqual(set(got), set(want), key)
            elif tolerant(key) and isinstance(want, int) and want:
                self.assertLessEqual(
                    abs(got - want), max(2, want // 100), f"{key}: {got} vs {want}"
                )
            else:
                self.assertEqual(got, want, key)
        if "picture" not in e:
            return
        if e["picture"] is None:
            self.assertIsNone(out["picture"], "no picture expected")
            return
        want = e["picture"]
        self.assertIsNotNone(out["picture"], "picture expected")
        for key in ("type", "mime", "source"):
            self.assertEqual(out["picture"][key], want[key], f"picture {key}")
        pic = self.dir / (e["file"] + ".got")
        self.dump(e["file"], e["options"], picture=pic)
        self.assertEqual(pic.read_bytes(), (self.dir / want["file"]).read_bytes(), "picture bytes")

    def test_imelody(self):
        path = self.dir / "timing.imy"
        header = b"BEGIN:IMELODY\r\nVERSION:1.2\r\nFORMAT:CLASS1.0\r\nNAME:Timing\r\nBEAT:120\r\nMELODY:"
        path.write_bytes(header + b"(r2@2)ledoffr2.\r\nEND:IMELODY\r\n")
        status, tag = self.dump(path.name, {})
        self.assertEqual(status, 0)
        self.assertEqual(tag["format"], "iMelody")
        self.assertEqual(tag["duration_ms"], 1750)
        self.assertEqual(tag["title"], "Timing")
        path.write_bytes(header + b"((r2@0)@0)\r\nEND:IMELODY\r\n")
        self.assertNotEqual(self.dump(path.name, {})[0], 0)

    def test_imelody_name(self):
        path = self.dir / "name.imy"

        def title(name, legacy):
            path.write_bytes(
                b"BEGIN:IMELODY\r\nVERSION:1.2\r\nFORMAT:CLASS1.0\r\nNAME:" + name
                + b"\r\nBEAT:120\r\nMELODY:c2\r\nEND:IMELODY\r\n")
            return self.dump(path.name, {"legacy": legacy})[1]["title"]

        self.assertEqual(title("Мелодия".encode("cp1251"), "cp1251"), "Мелодия")
        self.assertEqual(title("Müller".encode("latin1"), "latin1"), "Müller")
        self.assertEqual(title("Мелодия".encode(), "latin1"), "Мелодия")
        # Cut at 63 bytes, inside a letter.
        for legacy in ("latin1", "cp1251"):
            self.assertEqual(title(("Щ" * 80).encode(), legacy), "Щ" * 31)
            self.assertEqual(title(("x" + "語" * 40).encode(), legacy), "x" + "語" * 20)
        self.assertEqual(title(("Щ" * 80).encode("cp1251"), "cp1251"), "Щ" * 63)

    def test_cut_titles(self):
        """Fields of a fixed size, as programs fill them: cut at a byte, also inside a letter."""
        path = self.dir / "cut.mp3"

        def title(tag, legacy="cp1251"):
            path.write_bytes((self.dir / "id3v23-cp1251.mp3").read_bytes()[-2000:] + tag)
            return self.dump(path.name, {"legacy": legacy})[1]["title"]

        def v1(text):
            return b"TAG" + text[:30].ljust(125, b"\0")

        self.assertEqual(title(v1(("x" + "Щ" * 30).encode())), "x" + "Щ" * 14)
        self.assertEqual(title(v1(("語" * 9 + "😀").encode())), "語" * 9)
        self.assertEqual(title(v1("Её Я".encode("cp1251"))), "Её Я")
        self.assertEqual(title(v1(("Щ" * 30).encode("cp1251"))), "Щ" * 30)
        self.assertEqual(title(v1(("e" * 29 + "é").encode("latin1")), "latin1"), "e" * 29 + "é")
        midi = self.dir / "cut.mid"
        name = ("x" + "Щ" * 40).encode()
        track = b"\0\xff\x03" + bytes([len(name)]) + name + b"\0\x90\x40\x40\x60\x80\x40\0\0\xff\x2f\0"
        midi.write_bytes(b"MThd\0\0\0\6\0\0\0\1\0\x60MTrk" + len(track).to_bytes(4, "big") + track)
        self.assertEqual(self.dump(midi.name, {"legacy": "cp1251"})[1]["title"], "x" + "Щ" * 31)

    def test_fixtures(self):
        for e in self.entries:
            if e["hostile"]:
                continue
            with self.subTest(file=e["file"]):
                self.check_entry(e)

    def test_hostile(self):
        """Broken and hostile files parse to what can be read, or fail cleanly."""
        n = 0
        for e in self.entries:
            if not e["hostile"]:
                continue
            n += 1
            with self.subTest(file=e["file"]):
                self.check_entry(e)
        self.assertGreater(n, 20)

    def test_cp1251_setting_is_a_parameter(self):
        """The same file reads differently under the two legacy settings."""
        _, a = self.dump("id3v23-cp1251.mp3", {"legacy": "cp1251"})
        _, b = self.dump("id3v23-cp1251.mp3", {"legacy": "latin1"})
        self.assertEqual(a["title"], "Привет, мир")
        self.assertNotEqual(a["title"], b["title"])

    def test_fuzz(self):
        """Mutated copies of every fixture (bit flips, size fields, truncation)."""
        fuzz = os.environ.get("TAGFUZZ")
        if not fuzz:
            self.skipTest("TAGFUZZ not set")
        files = sorted(
            str(p)
            for p in self.dir.iterdir()
            if p.suffix in (".mp3", ".m4a", ".flac", ".ogg", ".wav", ".aac", ".amr")
        )
        p = subprocess.run([fuzz, "--iterations", "60", *files], capture_output=True, timeout=600)
        err = p.stderr.decode("utf-8", "replace")
        for mark in SANITIZER_MARKS:
            self.assertNotIn(mark, err, err[-4000:])
        self.assertEqual(p.returncode, 0, err[-4000:])


if __name__ == "__main__":
    unittest.main()
