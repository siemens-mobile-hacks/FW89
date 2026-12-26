# SPDX-License-Identifier: MIT
"""mediad's scan, index, thumbnails and playlists over generated cards, under ASan and UBSan.

Run by ctest (media.mediad.library), which sets MEDIATOOL and FW89_MEDIA_WORK.
FW89_MEDIA_TRACKS sets the size of the synthetic card (default 1000).
"""

import json
import os
import shutil
import subprocess
import struct
import sys
import time
import unittest
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = Path(os.environ.get("FW89_ROOT", HERE.parents[2]))
WORK = Path(os.environ.get("FW89_MEDIA_WORK", ROOT / "build" / "host-tests" / "media")).resolve()
GEN = ROOT / "test" / "fixtures" / "media" / "gen.py"
SANITIZER_MARKS = ("AddressSanitizer", "LeakSanitizer", "runtime error:")
TRACKS = int(os.environ.get("FW89_MEDIA_TRACKS", "1000"))

TF_TITLE_FROM_NAME, TF_COVER_EMBEDDED, TF_COVER_FOLDER = 1, 2, 4
QUAD = [[255, 0, 0], [0, 255, 0], [0, 0, 255], [255, 255, 0]]


def run_tool(*args):
    p = subprocess.run([os.environ["MEDIATOOL"], *map(str, args)], capture_output=True, timeout=600)
    err = p.stderr.decode("utf-8", "replace")
    if any(mark in err for mark in SANITIZER_MARKS) or p.returncode != 0:
        raise AssertionError(f"mediatool {args}: exit {p.returncode}\n{err}")
    return json.loads(p.stdout.decode("utf-8"))


def close(a, b, tol):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def album_color(album):
    a = int(album.split()[-1])
    return [(a * 37) % 256, (a * 91) % 256, (a * 53) % 256]


class Library(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get("MEDIATOOL"):
            raise unittest.SkipTest("MEDIATOOL not set (run through ctest)")
        cls.dir = WORK / "library"
        shutil.rmtree(cls.dir, ignore_errors=True)
        cls.card = cls.dir / "card"
        subprocess.run(
            [
                sys.executable,
                str(GEN),
                "library",
                str(cls.dir),
                "-n",
                str(TRACKS),
                "--card",
                str(cls.card),
            ],
            check=True,
        )
        cls.meta = json.loads((cls.dir / "library.json").read_text(encoding="utf-8"))
        cls.cache = cls.dir / "cache"
        t0 = time.monotonic()
        cls.scan = run_tool("scan", "--legacy", "cp1251", cls.cache, cls.card)
        cls.wall = time.monotonic() - t0
        cls.dump = run_tool("dump", "--legacy", "cp1251", cls.cache)
        cls.by_path = {t["path"]: t for t in cls.dump["tracks"]}

    def real(self, path):
        return str(self.card) + path[len("/card") :]

    def test_scan_stats(self):
        s = self.scan
        print(
            f"\nscan of {TRACKS + 1} audio files on the host: {s['elapsed_ms']} ms "
            f"(wall {self.wall:.2f} s under ASan), heap peak {s['mem_peak']} bytes, "
            f"after {s['mem_after']} bytes",
            file=sys.stderr,
        )
        self.assertEqual(s["status"], 0)
        self.assertEqual(s["audio"], TRACKS + 1)
        self.assertEqual(s["parsed"], TRACKS + 1)
        self.assertEqual(s["reused"], 0)
        self.assertEqual(s["unreadable"], 0)
        self.assertEqual(s["playlists"], 2)
        self.assertEqual(s["tracks"], TRACKS + 1)
        albums = (TRACKS + 9) // 10
        # Identical pictures (the colours repeat every 256 albums) are decoded once.
        colors = {tuple(album_color(f"Album {a}")) for a in range(albums) if a % 4 in (0, 1)}
        self.assertEqual(s["covers_new"], len(colors))
        self.assertEqual(s["covers_failed"], 0)

    def test_tracks(self):
        self.assertEqual(len(self.dump["tracks"]), len(self.meta["tracks"]))
        for want in self.meta["tracks"]:
            got = self.by_path.get(self.real(want["path"]))
            self.assertIsNotNone(got, want["path"])
            for key in ("title", "artist", "album", "track", "year", "genre"):
                self.assertEqual(got[key], want[key], f"{want['path']}: {key}")
            self.assertEqual(got["cover"] != 0, want["cover"], want["path"])
            if want["cover"]:
                self.assertTrue(got["flags"] & (TF_COVER_EMBEDDED | TF_COVER_FOLDER))
            self.assertGreater(got["duration_ms"], 0)
        untagged = self.by_path[str(self.card / "Music" / "untagged.mp3")]
        self.assertTrue(untagged["flags"] & TF_TITLE_FROM_NAME)

    def test_views(self):
        d, tracks = self.dump, self.dump["tracks"]
        self.assertEqual(sorted(d["songs"]), list(range(len(tracks))))
        titles = [tracks[i]["title"].casefold() for i in d["songs"]]
        self.assertEqual(titles, sorted(titles))
        names = [a["name"] for a in d["artists"]]
        self.assertEqual(names[-1], "", "unknown artist last")
        self.assertEqual(names[:-1], sorted(names[:-1], key=str.casefold))
        self.assertEqual(sum(a["tracks"] for a in d["artists"]), len(tracks))
        album_names = {a["id"]: a for a in d["albums"]}
        for a in d["artists"]:
            years = [album_names[i]["year"] for i in a["albums"]]
            self.assertEqual(years, sorted(years), a["name"])
        for a in d["albums"]:
            if not a["name"]:
                continue
            nums = [tracks[i]["track"] for i in a["tracks"]]
            self.assertEqual(nums, sorted(nums), a["name"])
            self.assertTrue(all(tracks[i]["album"] == a["name"] for i in a["tracks"]))
            self.assertEqual(a["duration_ms"], sum(tracks[i]["duration_ms"] for i in a["tracks"]))
        genres = [g["name"] for g in d["genres"]]
        self.assertEqual(genres[-1], "")
        self.assertEqual(genres[:-1], sorted(genres[:-1], key=str.casefold))
        self.assertEqual(sum(len(g["tracks"]) for g in d["genres"]), len(tracks))
        paths = [f["path"] for f in d["folders"]]
        self.assertEqual(paths, sorted(paths, key=str.casefold))
        for f in d["folders"]:
            files = [tracks[i]["path"].rsplit("/", 1)[1] for i in f["tracks"]]
            self.assertEqual(files, sorted(files))

    def test_playlists(self):
        lists = {p["name"]: p for p in self.dump["playlists"]}
        self.assertEqual(list(lists), ["Mix", "Old"])
        for name, want in self.meta["playlists"].items():
            got = lists[Path(name).stem]
            self.assertEqual(got["path"], self.real(name))
            paths = [self.dump["tracks"][i]["path"] for i in got["tracks"]]
            self.assertEqual(paths, [self.real(p) for p in want], name)
        # Without the cp1251 setting the old playlist's Cyrillic paths don't resolve.
        latin = run_tool("dump", self.cache)
        old = [p for p in latin["playlists"] if p["name"] == "Old"][0]
        self.assertEqual(old["tracks"], [])

    def test_thumbnails(self):
        seen = set()
        for t in self.dump["tracks"]:
            if not t["cover"] or t["cover"] in seen:
                continue
            seen.add(t["cover"])
            th = run_tool("thumb", self.cache, t["cover"])
            # Past the pack's budget (4 MiB) new covers come without the player size.
            self.assertIn(th["mask"], (3, 7))
            want = album_color(t["album"])
            for size, edge in zip(th["sizes"], (36, 52, 128)):
                if size is None:
                    self.assertEqual(th["mask"], 3)
                    continue
                self.assertEqual(size["edge"], edge)
                for q in size["quadrants"]:
                    self.assertTrue(close(q, want, 14), f"{t['album']}: {q} vs {want}")
        self.assertGreater(len(seen), 0)

    def test_phone_tones(self):
        """The stock phones' tones are songs, subtitles of the same extension are not."""
        card = self.dir / "tones"
        card.mkdir(exist_ok=True)
        words = struct.pack("<8H", 0xFFFA, 0, 440, 500, 0xFFFF, 500, 0xFFF9, 3)
        (card / "ring.srt").write_bytes(struct.pack("<4sHH", b"SRTF", 0, len(words)) + words)
        (card / "film.srt").write_text("1\n00:00:01,000 --> 00:00:02,000\nHello\n")
        cache = self.dir / "cache-tones"
        s = run_tool("scan", cache, card)
        self.assertEqual((s["audio"], s["unreadable"]), (1, 0))
        (track,) = run_tool("dump", cache)["tracks"]
        self.assertTrue(track["path"].endswith("ring.srt"))
        self.assertEqual(track["duration_ms"], 2988)  # 6 x 108 ticks of 60/13 ms

    def test_rescan(self):
        cache = self.dir / "cache-rescan"
        shutil.copytree(self.cache, cache)
        s = run_tool("scan", "--legacy", "cp1251", cache, self.card)
        self.assertEqual((s["parsed"], s["reused"], s["covers_new"]), (0, TRACKS + 1, 0))
        self.assertEqual(s["generation"], self.scan["generation"] + 1)
        self.assertEqual(
            run_tool("dump", "--legacy", "cp1251", cache)["tracks"], self.dump["tracks"]
        )
        # A changed file is read again, a removed one leaves, a new folder cover is decoded.
        victim = Path(self.real(self.meta["tracks"][5]["path"]))
        gone = Path(self.real(self.meta["tracks"][6]["path"]))
        st = victim.stat()
        os.utime(victim, (st.st_atime, st.st_mtime + 10))
        gone_bytes = gone.read_bytes()
        gone.unlink()
        cover = self.card / "Music" / "folder.jpg"
        shutil.copy(next(self.card.glob("Music/*/*/folder.jpg")), cover)
        try:
            s = run_tool("scan", "--legacy", "cp1251", cache, self.card)
            self.assertEqual(s["parsed"], 1)
            self.assertEqual(s["reused"], TRACKS - 1)
            self.assertEqual(s["tracks"], TRACKS)
            # The new folder image is a copy of an album's: same key, nothing decoded.
            self.assertEqual(s["covers_new"], 0)
            d = run_tool("dump", cache)
            self.assertNotIn(str(gone), {t["path"] for t in d["tracks"]})
            # The untagged file is unchanged, but it gets the folder image added next to it.
            untagged = [t for t in d["tracks"] if t["path"].endswith("/untagged.mp3")][0]
            self.assertTrue(untagged["flags"] & TF_COVER_FOLDER)
            self.assertIn(untagged["cover"], {t["cover"] for t in self.dump["tracks"]})
        finally:
            gone.write_bytes(gone_bytes)
            cover.unlink()

    def test_compact_density(self):
        cache = self.dir / "cache-compact"
        s = run_tool("scan", "--compact", cache, self.card / "Music" / "Artist 000")
        self.assertGreater(s["covers_new"], 0)
        d = run_tool("dump", "--compact", cache)
        key = next(t["cover"] for t in d["tracks"] if t["cover"])
        th = run_tool("thumb", cache, key)
        self.assertEqual([x["edge"] for x in th["sizes"]], [22, 28, 56])


class Covers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get("MEDIATOOL"):
            raise unittest.SkipTest("MEDIATOOL not set (run through ctest)")
        cls.dir = WORK / "covers"
        shutil.rmtree(cls.dir, ignore_errors=True)
        subprocess.run([sys.executable, str(GEN), "covers", str(cls.dir)], check=True)
        cls.entries = json.loads((cls.dir / "covers.json").read_text(encoding="utf-8"))

    def test_covers(self):
        for e in self.entries:
            with self.subTest(file=e["file"]):
                args = ["cover"]
                if e["bg"] is not None:
                    args += ["--bg", f"{e['bg']:06x}"]
                out = run_tool(*args, self.dir / e["file"])
                self.assertEqual(out["result"], e["expect"])
                if e["expect"] != "ok":
                    continue
                for size in out["sizes"]:
                    for got, want in zip(size["quadrants"], e["quadrants"]):
                        self.assertTrue(close(got, want, 20), f"{size['edge']}: {got} vs {want}")
                # Decoding works in a bounded amount of memory whatever the picture's size.
                self.assertLess(
                    out["mem_peak"], 200 * 1024 if e["file"].endswith(".jpg") else 850 * 1024
                )

    def test_embedded(self):
        """Pictures of every container reach the pack, and hostile files don't hurt the scan."""
        tags = self.dir / "tags"
        subprocess.run([sys.executable, str(GEN), "tags", str(tags)], check=True)
        expected = json.loads((tags / "expected.json").read_text(encoding="utf-8"))
        cache = self.dir / "cache"
        s = run_tool("scan", cache, tags)
        self.assertEqual(s["status"], 0)
        d = run_tool("dump", cache)
        by_name = {t["path"].rsplit("/", 1)[1]: t for t in d["tracks"]}
        checked = 0
        for e in expected:
            if e["hostile"] or not e.get("picture"):
                continue
            with self.subTest(file=e["file"]):
                t = by_name[e["file"]]
                self.assertTrue(t["flags"] & TF_COVER_EMBEDDED)
                th = run_tool("thumb", cache, t["cover"])
                for got, want in zip(th["sizes"][2]["quadrants"], QUAD):
                    self.assertTrue(close(got, want, 24), f"{got} vs {want}")
                checked += 1
        self.assertGreaterEqual(checked, 10)
        (cache / "thumbs.pack").unlink()
        rebuilt = run_tool("scan", cache, tags)
        self.assertGreater(rebuilt["covers_new"], 0)
        for t in by_name.values():
            if t["flags"] & TF_COVER_EMBEDDED:
                self.assertTrue(run_tool("thumb", cache, t["cover"])["sizes"])


    def test_low_heap(self):
        """A progressive cover the free heap has no room for now is read again by the next scan."""
        from PIL import Image

        songs, cache = self.dir / "low", self.dir / "cache-low"
        songs.mkdir()
        Image.new("RGB", (400, 400), (200, 30, 30)).save(
            songs / "cover.jpg", quality=90, progressive=True)
        picture = (songs / "cover.jpg").read_bytes()
        (songs / "cover.jpg").unlink()
        apic = b"\0image/jpeg\0\x03\0" + picture
        size = len(apic) + 10
        head = b"ID3\3\0\0" + bytes(size >> s & 127 for s in (21, 14, 7, 0))
        (songs / "a.mp3").write_bytes(
            head + b"APIC" + struct.pack(">I", len(apic)) + b"\0\0" + apic)
        # No block over 1 MiB: less than the decoder's reserve.
        options = os.environ.get("ASAN_OPTIONS", "")
        env = dict(os.environ, ASAN_OPTIONS=options
                   + ":allocator_may_return_null=1:max_allocation_size_mb=1")
        p = subprocess.run([os.environ["MEDIATOOL"], "scan", str(cache), str(songs)],
                           capture_output=True, timeout=600, env=env)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(json.loads(p.stdout)["covers_failed"], 1)
        self.assertEqual(run_tool("scan", cache, songs)["covers_new"], 1)
        self.assertEqual(run_tool("scan", cache, songs)["parsed"], 0)


class Fit(unittest.TestCase):
    """mediad/image.h: a picture fitted to a screen (the idle wallpaper), centre-cropped."""

    @classmethod
    def setUpClass(cls):
        if not os.environ.get("MEDIATOOL"):
            raise unittest.SkipTest("MEDIATOOL not set (run through ctest)")
        from PIL import Image

        cls.dir = WORK / "fit"
        shutil.rmtree(cls.dir, ignore_errors=True)
        cls.dir.mkdir(parents=True)
        wide = Image.new("RGB", (800, 400), (255, 0, 0))
        wide.paste((0, 0, 255), (400, 0, 800, 400))
        wide.save(cls.dir / "wide.jpg", quality=95)
        tall = Image.new("RGBA", (200, 600), (0, 255, 0, 255))
        tall.paste((255, 255, 255, 255), (0, 200, 200, 400))
        tall.paste((0, 0, 0, 0), (0, 400, 200, 600))
        tall.save(cls.dir / "tall.png")
        big = Image.new("RGB", (4000, 3000), (255, 255, 0))
        big.paste((0, 255, 255), (0, 1500, 4000, 3000))
        big.save(cls.dir / "big.jpg", quality=90)
        Image.new("RGB", (1000, 1000)).save(cls.dir / "huge.png")
        (cls.dir / "text.jpg").write_text("not a picture")
        # The rest goes through mediad/picture.h's decoders (D76).
        wide.save(cls.dir / "wide.webp", quality=90)
        wide.quantize(16).save(cls.dir / "wide.gif")
        big.resize((1600, 1200)).save(cls.dir / "big-progressive.jpg", quality=90, progressive=True)
        ihdr = struct.pack(">IIBBBBB", 20000, 20000, 8, 2, 0, 0, 0)
        (cls.dir / "giant.png").write_bytes(
            b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 13) + b"IHDR" + ihdr
            + struct.pack(">I", zlib.crc32(b"IHDR" + ihdr)))

    def fit(self, name, w, h, *points):
        return run_tool("fit", self.dir / name, w, h, *(f"{x},{y}" for x, y in points))

    def test_crop_sides(self):
        """A wide picture loses its sides: red left, blue right at 240x320 and 132x176."""
        for w, h in ((240, 320), (132, 176)):
            out = self.fit("wide.jpg", w, h, (w // 4, h // 2), (w * 3 // 4, h // 2))
            self.assertEqual(out["result"], "ok")
            self.assertTrue(close(out["points"][0], [255, 0, 0], 24), out)
            self.assertTrue(close(out["points"][1], [0, 0, 255], 24), out)

    def test_crop_top_bottom_and_upscale(self):
        """A narrow PNG (scaled up) loses its top and bottom; transparency shows bg 0x102030."""
        out = self.fit("tall.png", 240, 320, (120, 5), (120, 160), (120, 315))
        self.assertEqual(out["result"], "ok")
        for got, want in zip(out["points"], ([0, 255, 0], [255, 255, 255], [16, 32, 48])):
            self.assertTrue(close(got, want, 8), out)

    def test_orientation(self):
        """A photo turned by its Exif tag is upright, from both decoders and at no more memory."""
        from PIL import Image

        w, h = 240, 320
        points = [(60, 40), (180, 40), (60, 280), (180, 280)]
        up = Image.new("RGB", (600, 800))
        for q, c in enumerate(QUAD):
            up.paste(tuple(c), (300 * (q % 2), 400 * (q // 2), 300 * (q % 2) + 300, 400 * (q // 2) + 400))
        peak = {}
        for progressive in (False, True):
            for tag, turn in ((1, None), (3, Image.ROTATE_180), (6, Image.ROTATE_90),
                              (8, Image.ROTATE_270)):
                with self.subTest(orientation=tag, progressive=progressive):
                    exif = Image.Exif()
                    exif[0x0112] = tag
                    lying = up.transpose(turn) if turn is not None else up
                    lying.save(self.dir / "turned.jpg", quality=95, exif=exif,
                               progressive=progressive)
                    out = self.fit("turned.jpg", w, h, *points)
                    self.assertEqual(out["result"], "ok")
                    for got, want in zip(out["points"], QUAD):
                        self.assertTrue(close(got, want, 24), out)
                    peak.setdefault(progressive, out["mem_peak"])
                    self.assertLess(out["mem_peak"], peak[progressive] * 1.1)

    def test_big_jpeg_bounded_memory(self):
        out = self.fit("big.jpg", 240, 320, (120, 40), (120, 280))
        self.assertEqual(out["result"], "ok")
        self.assertTrue(close(out["points"][0], [255, 255, 0], 24), out)
        self.assertTrue(close(out["points"][1], [0, 255, 255], 24), out)
        self.assertLess(out["mem_peak"], 600 * 1024)

    def test_other_formats(self):
        """WebP, GIF, a progressive JPEG and a PNG past the cover-art limit (D76)."""
        for name in ("wide.webp", "wide.gif"):
            out = self.fit(name, 132, 176, (33, 88), (99, 88))
            self.assertEqual(out["result"], "ok", name)
            self.assertTrue(close(out["points"][0], [255, 0, 0], 24), (name, out))
            self.assertTrue(close(out["points"][1], [0, 0, 255], 24), (name, out))
        out = self.fit("big-progressive.jpg", 240, 320, (120, 40), (120, 280))
        self.assertEqual(out["result"], "ok")
        self.assertTrue(close(out["points"][0], [255, 255, 0], 24), out)
        self.assertTrue(close(out["points"][1], [0, 255, 255], 24), out)
        self.assertEqual(self.fit("huge.png", 240, 320, (120, 160))["result"], "ok")

    def test_refused(self):
        self.assertEqual(self.fit("giant.png", 240, 320)["result"], "too_big")
        self.assertEqual(self.fit("text.jpg", 240, 320)["result"], "decode")
        self.assertEqual(self.fit("missing.png", 240, 320)["result"], "missing")


if __name__ == "__main__":
    unittest.main()
