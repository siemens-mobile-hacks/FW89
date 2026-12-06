#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Embed icons, fonts and design tokens into the UI mockup page.

The page doc/ui/mockups/index.html must work from the file alone, so its fonts, icons and tokens
live inside it between "@generated <name> begin/end" markers. This tool rewrites those blocks:

  icons   SVG symbols from assets/icons/phosphor/{bold,fill}/, ids "b-<name>" and "f-<name>"
  tokens  doc/ui/tokens.json as `const TOKENS = {...};`
  images  assets/images/boot/boot-source.webp (the boot screen) as a CSS data: URI
  fonts   only with --noto/--noto-jp: Noto Sans (Latin, Greek, Cyrillic) and Noto Sans JP
          (just the CJK characters the page uses), subset to WOFF2 and inlined as data: URIs.
          Noto Sans JP is declared twice: as itself, and as "Noto Sans JP Caption" scaled so that
          CJK in compact (S75) captions renders at the size tokens.json gives as caption.cjkSize.
          Without --noto the existing fonts block is kept.

--phosphor DIR first copies the icons named in assets/icons/phosphor/ICONS from an unpacked
@phosphor-icons/core package. Font work needs fontTools and brotli.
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
PAGE = ROOT / "doc/ui/mockups/index.html"
TOKENS = ROOT / "doc/ui/tokens.json"
ICONS = ROOT / "assets/icons/phosphor"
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
		if out.exists():
			shutil.rmtree(out)
		out.mkdir(parents=True)
		for name in icon_names():
			shutil.copy(pkg / "assets" / weight / f"{name}-{weight}.svg", out)
	shutil.copy(pkg / "LICENSE", ICONS / "LICENSE")


def sprite():
	symbols = []
	for weight, prefix in WEIGHTS.items():
		for name in icon_names():
			svg = (ICONS / weight / f"{name}-{weight}.svg").read_text(encoding="utf-8")
			inner = re.search(r"<svg[^>]*>(.*)</svg>", svg, re.S).group(1).strip()
			symbols.append(f'<symbol id="{prefix}-{name}" viewBox="0 0 256 256">{inner}</symbol>')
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
	PAGE.write_text(page, encoding="utf-8")
	print(f"wrote {PAGE.relative_to(ROOT)} ({len(page.encode())} bytes)")


if __name__ == "__main__":
	main()
