#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Embed icons, fonts and design tokens into the UI mockup page.

The page doc/ui/mockups/index.html must work from the file alone, so its fonts, icons and tokens
live inside it between "@generated <name> begin/end" markers. This tool rewrites those blocks:

  icons   SVG symbols from assets/icons/phosphor/{bold,fill}/, ids "b-<name>" and "f-<name>",
          the vector path in a group hidden by the custom property --pv: none
  pixel-icons  the pixel-art icons of assets/icons/pixel/<size>.txt (D35) as `const PIXEL_ICONS`:
          per size, the 1-bit grids of every icon in ICONS order, bold then fill, packed MSB first
          and base64-encoded. The page adds them to the symbols at load, one nested <svg> per
          size, shown when --p<size>: inline reaches it (set for a density whose iconSource is
          "pixel")
  tokens  doc/ui/tokens.json as `const TOKENS = {...};`
  images  assets/images/boot/boot-source.webp (the boot screen) as a CSS data: URI
  fonts   only with --noto/--noto-jp: Noto Sans (Latin, Greek, Cyrillic) and Noto Sans JP
          (just the CJK characters the page uses), subset to WOFF2 and inlined as data: URIs.
          Noto Sans JP is declared twice: as itself, and as "Noto Sans JP Caption" scaled so that
          CJK in compact (S75) captions renders at the size tokens.json gives as caption.cjkSize.
          Without --noto the existing fonts block is kept.
  pixel   the pixel fonts of a density whose fontSource is "pixel" (D35), built from the faces
          tools/fonts/build_pixel_fonts.py uses, reduced to the characters of the page: one
          family per type style ("FW89 Caption", "FW89 Body" with its strong weight, "FW89 Title",
          "FW89 Headline", "FW89 Clock") and the CJK fallback "FW89 CJK" (also as "FW89 CJK
          Caption" and "FW89 CJK Title", size-adjusted so its 12 px pixels stay whole in 10 and
          13 px text). Every font pixel is a square of 1/size em, so at the style's CSS size a
          font pixel is a CSS pixel; the ascent and descent fill the style's line with the
          firmware's baseline. No anti-aliasing beyond the browser's edges, no hinting.

--phosphor DIR first copies the icons named in assets/icons/phosphor/ICONS from an unpacked
@phosphor-icons/core package. Needs fontTools and brotli (tools/requirements.txt).
"""

import argparse
import base64
import io
import json
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/fonts"))
sys.path.insert(0, str(ROOT / "tools/ui"))
PAGE = ROOT / "doc/ui/mockups/index.html"
TOKENS = ROOT / "doc/ui/tokens.json"
ICONS = ROOT / "assets/icons/phosphor"
OWN = {"key-press", "key-hold"}  # drawn for FW89 (assets/icons/phosphor/PROVENANCE)
BOOT_IMAGE = ROOT / "assets/images/boot/boot-source.webp"
WEIGHTS = {"bold": "b", "fill": "f"}

NOTO_RANGES = (
	"U+0020-007E,U+00A0-017F,U+0192,U+02C6-02DC,U+0370-03FF,U+0400-045F,U+0490-0491,"
	"U+2000-206F,U+20AC,U+2116,U+2122,U+2190-2195,U+2212"
)
CJK = re.compile("[　-ヿ㐀-䶿一-鿿＀-￯]")
FEATURES = ["kern", "liga", "calt", "ccmp", "locl", "mark", "mkmk", "tnum", "lnum", "case"]


def block(text, name, body, css):
	if css:
		begin, end = f"/* @generated {name} begin */", f"/* @generated {name} end */"
	else:
		begin, end = f"<!-- @generated {name} begin -->", f"<!-- @generated {name} end -->"
	pat = re.compile(re.escape(begin) + ".*?" + re.escape(end), re.S)
	if not pat.search(text):
		sys.exit(f"marker for {name} not found in {PAGE}")
	return pat.sub(lambda _: f"{begin}\n{body}\n{end}", text, count=1)


def icon_names():
	lines = (ICONS / "ICONS").read_text(encoding="utf-8").splitlines()
	return [n.strip() for n in lines if n.strip() and not n.startswith("#")]


def import_phosphor(pkg):
	pkg = Path(pkg)
	for weight in WEIGHTS:
		out = ICONS / weight
		out.mkdir(parents=True, exist_ok=True)
		for old in out.glob("*.svg"):
			if old.stem.removesuffix(f"-{weight}") not in OWN:
				old.unlink()
		for name in icon_names():
			if name not in OWN:
				shutil.copy(pkg / "assets" / weight / f"{name}-{weight}.svg", out)
	shutil.copy(pkg / "LICENSE", ICONS / "LICENSE")


def pixel_icons():
	"""const PIXEL_ICONS: {names, data: {size: base64 bits}}."""
	import gen_pixel_icons
	names, data = icon_names(), {}
	for f in sorted(gen_pixel_icons.SRC.glob("*.txt"), key=lambda f: int(f.stem)):
		n = int(f.stem)
		grids = gen_pixel_icons.parse(f, n)
		bits = [b for name in names for w in WEIGHTS for row in grids[(name, w)] for b in row]
		bits += [0] * (-len(bits) % 8)
		raw = bytes(int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8))
		data[str(n)] = base64.b64encode(raw).decode("ascii")
	return "const PIXEL_ICONS = " + json.dumps({"names": names, "data": data}) + ";"


def sprite():
	symbols = []
	for weight, prefix in WEIGHTS.items():
		for name in icon_names():
			svg = (ICONS / weight / f"{name}-{weight}.svg").read_text(encoding="utf-8")
			inner = re.search(r"<svg[^>]*>(.*)</svg>", svg, re.S).group(1).strip()
			symbols.append(f'<symbol id="{prefix}-{name}" viewBox="0 0 256 256">'
			               f'<g style="display:var(--pv,inline)">{inner}</g></symbol>')
	return '<svg xmlns="http://www.w3.org/2000/svg" style="display:none">\n' + "\n".join(symbols) + "\n</svg>"


def woff2(path, axes, unicodes=None, text=None):
	from fontTools import subset
	from fontTools.ttLib import TTFont
	from fontTools.varLib import instancer

	tmp = io.BytesIO()
	instancer.instantiateVariableFont(TTFont(path), axes).save(tmp)
	tmp.seek(0)
	font = TTFont(tmp)
	opts = subset.Options()
	opts.flavor = "woff2"
	opts.layout_features = FEATURES
	opts.name_IDs = ["*"]
	sub = subset.Subsetter(opts)
	sub.populate(unicodes=unicodes or [], text=text or "")
	sub.subset(font)
	buf = io.BytesIO()
	font.flavor = "woff2"
	font.save(buf)
	return base64.b64encode(buf.getvalue()).decode("ascii"), len(buf.getvalue())


def parse_ranges(spec):
	out = []
	for part in spec.split(","):
		a, _, b = part.removeprefix("U+").partition("-")
		out.extend(range(int(a, 16), int(b or a, 16) + 1))
	return out


def fonts(page, noto, noto_jp, tokens):
	plain = re.sub(r"@generated (\w+) begin.*?@generated \1 end", "", page, flags=re.S)
	cjk = "".join(sorted(set(CJK.findall(plain))))
	latin, n1 = woff2(noto, {"wdth": (75, 100), "wght": (400, 700)}, unicodes=parse_ranges(NOTO_RANGES))
	jp, n2 = woff2(noto_jp, {"wght": (400, 700)}, text=cjk)
	print(f"Noto Sans subset {n1} bytes, Noto Sans JP subset {n2} bytes ({len(cjk)} characters)")
	face = "@font-face{{font-family:'{}';src:url(data:font/woff2;base64,{}) format('woff2');font-weight:400 700;{}font-display:block}}"
	cap = tokens["density"]["compact"]["type"]["caption"]
	text_px, cjk_px = cap["size"], cap.get("cjkSize", cap["size"])
	return "\n".join([
		face.format("Noto Sans", latin, "font-stretch:75% 100%;"),
		face.format("Noto Sans JP", jp, ""),
		face.format("Noto Sans JP Caption", jp, f"size-adjust:{cjk_px / text_px * 100:g}%;"),
	])


PIXEL_UNIT = 64
PIXEL_FAMILIES = [  # family, CSS weights, type style
	("FW89 Caption", "100 900", "caption"),
	("FW89 Body", "100 500", "body"),
	("FW89 Body", "600 900", "bodyStrong"),
	("FW89 Title", "100 900", "title"),
	("FW89 Headline", "100 900", "headline"),
	("FW89 Clock", "100 900", "display"),
]
PIXEL_CJK = [("FW89 CJK", "body"), ("FW89 CJK Caption", "caption"), ("FW89 CJK Title", "title")]


def pixel_ttf(glyphs, size, line, base, family):
	"""A WOFF2 font whose glyphs are the bitmaps as squares of 1/size em."""
	from fontTools.fontBuilder import FontBuilder
	from fontTools.pens.ttGlyphPen import TTGlyphPen

	u = PIXEL_UNIT
	order, cmap, glyf, hmtx = [".notdef"], {}, {".notdef": TTGlyphPen(None).glyph()}, {".notdef": (size * u // 2, 0)}
	for cp, g in sorted(glyphs.items()):
		name = f"uni{cp:04X}"
		pen, xmin = TTGlyphPen(None), None
		for r, row in enumerate(g.rows):
			y = (g.y + g.h - 1 - r) * u
			x = 0
			while x < len(row):
				if not row[x]:
					x += 1
					continue
				w = 1
				while x + w < len(row) and row[x + w]:
					w += 1
				x0, x1 = (g.x + x) * u, (g.x + x + w) * u
				pen.moveTo((x0, y))
				pen.lineTo((x0, y + u))
				pen.lineTo((x1, y + u))
				pen.lineTo((x1, y))
				pen.closePath()
				xmin = x0 if xmin is None else min(xmin, x0)
				x += w
		order.append(name)
		cmap[cp] = name
		glyf[name] = pen.glyph()
		hmtx[name] = (g.adv * u, xmin or 0)
	asc, desc = (line - base) * u, base * u
	fb = FontBuilder(size * u, isTTF=True)
	fb.setupGlyphOrder(order)
	fb.setupCharacterMap(cmap)
	fb.setupGlyf(glyf)
	fb.setupHorizontalMetrics(hmtx)
	fb.setupHorizontalHeader(ascent=asc, descent=-desc)
	fb.setupOS2(version=4, sTypoAscender=asc, sTypoDescender=-desc, sTypoLineGap=0,
	            usWinAscent=asc, usWinDescent=desc, fsSelection=0x80)
	fb.setupNameTable({"familyName": family, "styleName": "Regular"})
	fb.setupPost()
	buf = io.BytesIO()
	fb.font.flavor = "woff2"
	fb.font.save(buf)
	return base64.b64encode(buf.getvalue()).decode("ascii"), len(buf.getvalue())


def pixel_fonts(page, tokens):
	import build_pixel_fonts as bpf
	import fontcfg

	plain = re.sub(r"@generated (\w+) begin.*?@generated \1 end", "", page, flags=re.S)
	used = {ord(c) for c in plain if c.isprintable()} | set(range(0x20, 0x7F))
	pcfg, fcfg = fontcfg.pixel(), fontcfg.config()
	faces = bpf.Faces(pcfg)
	main = sorted(used & {c for r in fcfg["range"] if r["enabled"] and not r["cjk"] for c in r["cps"]})
	cjk = sorted(used & {c for r in fcfg["range"] if r["enabled"] and r["cjk"] for c in r["cps"]})
	ty = tokens["density"]["compact"]["type"]
	face = "@font-face{{font-family:'{}';src:url(data:font/woff2;base64,{}) format('woff2');font-weight:{};{}font-display:block}}"
	out, total = [], 0
	for family, weights, style in PIXEL_FAMILIES:
		s = pcfg["style"][style]
		cps = fontcfg.family_codepoints(fcfg, "clock") if style == "display" else main
		glyphs, _ = bpf.pick(faces, s["faces"], cps, s.get("embolden", False))
		t = ty[style]
		data, n = pixel_ttf(glyphs, t["size"], t["line"], bpf.baseline(glyphs, t["line"], s.get("base")), family)
		total += n
		out.append(face.format(family, data, weights, ""))
	(key, c), = pcfg["cjk"].items()
	glyphs, _ = bpf.pick(faces, c["faces"], cjk, False)
	data, n = pixel_ttf(glyphs, int(key), c["line"], c["base"], "FW89 CJK")
	total += n
	for family, style in PIXEL_CJK:
		out.append(face.format(family, data, "100 900", f"size-adjust:{int(key) / ty[style]['size'] * 100:.4g}%;"))
	print(f"pixel fonts {total} bytes ({len(main)} characters, {len(cjk)} CJK)")
	return "\n".join(out)


def images():
	data = base64.b64encode(BOOT_IMAGE.read_bytes()).decode("ascii")
	return f".scr .bimg{{background-image:url(data:image/webp;base64,{data})}}"


def main():
	ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	ap.add_argument("--phosphor", help="unpacked @phosphor-icons/core package directory")
	ap.add_argument("--noto", help="NotoSans[wdth,wght].ttf from google/fonts")
	ap.add_argument("--noto-jp", help="NotoSansJP[wght].ttf from google/fonts")
	args = ap.parse_args()
	if bool(args.noto) != bool(args.noto_jp):
		ap.error("--noto and --noto-jp go together")

	if args.phosphor:
		import_phosphor(args.phosphor)
	page = PAGE.read_text(encoding="utf-8")
	page = block(page, "icons", sprite(), css=False)
	tokens = json.loads(TOKENS.read_text(encoding="utf-8"))
	page = block(page, "tokens", "const TOKENS = " + json.dumps(tokens, ensure_ascii=False) + ";", css=True)
	page = block(page, "images", images(), css=True)
	if args.noto:
		page = block(page, "fonts", fonts(page, args.noto, args.noto_jp, tokens), css=True)
	page = block(page, "pixel", pixel_fonts(page, tokens), css=True)
	page = block(page, "pixel-icons", pixel_icons(), css=True)
	PAGE.write_text(page, encoding="utf-8")
	print(f"wrote {PAGE.relative_to(ROOT)} ({len(page.encode())} bytes)")


if __name__ == "__main__":
	main()
