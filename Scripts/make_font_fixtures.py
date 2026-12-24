import struct
import sys
import zlib
from pathlib import Path

try:
	from fontTools.colorLib.builder import buildCOLR, buildCPAL
	from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
	from fontTools.fontBuilder import FontBuilder
	from fontTools.pens.ttGlyphPen import TTGlyphPen
	from fontTools.ttLib import newTable
	from fontTools.ttLib.tables.DefaultTable import DefaultTable
	from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0
	from fontTools.ttLib.tables.TupleVariation import TupleVariation
except ImportError:
	sys.exit("fontTools is required: python -m pip install fonttools")

OUT = Path(__file__).resolve().parent.parent / "Source" / "Tests" / "Fixtures" / "Fonts"

UPEM = 1000
GLYPHS = [".notdef", "space", "I", "question"]
CMAP = {0x20: "space", 0x49: "I", 0x3F: "question"}
STEM = (50, 150)
HEIGHT = 700


def rect(x0, x1, y0, y1):
	pen = TTGlyphPen(None)
	pen.moveTo((x0, y0))
	pen.lineTo((x0, y1))
	pen.lineTo((x1, y1))
	pen.lineTo((x1, y0))
	pen.closePath()
	return pen.glyph()


def empty():
	return TTGlyphPen(None).glyph()


def kern_table(pairs):
	table = newTable("kern")
	table.version = 0
	subtable = KernTable_format_0()
	subtable.version = 0
	subtable.coverage = 1
	subtable.format = 0
	subtable.kernTable = dict(pairs)
	table.kernTables = [subtable]
	return table


def build(name, weight, italic, advance, axes=None, deltas=None, kerning=None):
	fb = FontBuilder(UPEM, isTTF=True)
	fb.setupGlyphOrder(GLYPHS)
	fb.setupCharacterMap(CMAP)
	fb.setupGlyf({
		".notdef": rect(50, 450, 0, HEIGHT),
		"space": empty(),
		"I": rect(STEM[0], STEM[1], 0, HEIGHT),
		"question": rect(50, 250, 0, HEIGHT),
	})
	fb.setupHorizontalMetrics({
		".notdef": (500, 50),
		"space": (250, 0),
		"I": (advance, STEM[0]),
		"question": (300, 50),
	})
	fb.setupHorizontalHeader(ascent=800, descent=-200)
	style = ("Bold " if weight >= 700 else "") + ("Italic" if italic else "")
	style = style.strip() or "Regular"
	fb.setupNameTable({"familyName": "Shalltear Fixture " + name, "styleName": style})
	fs_selection = (0x01 if italic else 0) | (0x20 if weight >= 700 else 0) | (0x40 if not italic and weight < 700 else 0)
	fb.setupOS2(usWeightClass=weight, fsSelection=fs_selection, sTypoAscender=800, sTypoDescender=-200,
				sTypoLineGap=0, usWinAscent=800, usWinDescent=200)
	fb.setupHead(macStyle=(0x01 if weight >= 700 else 0) | (0x02 if italic else 0))
	fb.setupPost()
	if axes:
		fb.setupFvar(axes, [])
		variations = {}
		for glyph, tuples in (deltas or {}).items():
			variations[glyph] = [TupleVariation(region, [(0, 0)] * 4 + [(0, 0), (dx, 0), (0, 0), (0, 0)])
								 for region, dx in tuples]
		fb.setupGvar(variations)
	if kerning:
		fb.font["kern"] = kern_table(kerning)
	fb.save(str(OUT / (name + ".ttf")))


COLOR_ADVANCE = 1100
LAYER_COLORS = [(1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0), (0.0, 1.0, 0.0, 1.0), (1.0, 1.0, 0.0, 1.0), (0.5, 0.25, 0.0, 1.0)]
RED, BLUE, GREEN, YELLOW, BROWN = range(5)
STRIKES = {16: (1, 17, (0, 200, 0)), 32: (3, 18, (0, 0, 200)), 64: (5, 19, (200, 0, 0))}


def color_tables(fb, name):
	fb.setupHorizontalHeader(ascent=800, descent=-200)
	fb.setupNameTable({"familyName": "Shalltear Fixture " + name, "styleName": "Regular"})
	fb.setupOS2(usWeightClass=400, fsSelection=0x40, sTypoAscender=800, sTypoDescender=-200, sTypoLineGap=0,
				usWinAscent=800, usWinDescent=200)
	fb.setupHead()
	fb.setupPost()


def build_color_layers():
	glyphs = {
		".notdef": rect(50, 450, 0, HEIGHT),
		"space": empty(),
		"question": rect(50, 250, 0, HEIGHT),
		"copyright": rect(100, 700, 0, HEIGHT),
		"numbersign": rect(100, 600, 0, HEIGHT),
		"keycap": rect(0, 1000, -100, 800),
		"zwj": empty(),
		"vs16": empty(),
		"square": rect(100, 1000, -100, 800),
		"dot": rect(450, 650, 250, 450),
		"heart": rect(200, 900, 0, 600),
		"heartColor": rect(200, 900, 0, 600),
	}
	for name in ("smile", "man", "woman", "couple", "family", "thumb", "thumbAlt", "tone", "thumbTone", "keycapHash", "joinedWoman"):
		glyphs[name] = empty()
	advances = {name: COLOR_ADVANCE for name in glyphs}
	advances.update({"space": 250, "question": 300, "copyright": 800, "numbersign": 700, "keycap": 0, "zwj": 0, "vs16": 0})
	fb = FontBuilder(UPEM, isTTF=True)
	fb.setupGlyphOrder(list(glyphs))
	fb.setupCharacterMap({0x20: "space", 0x3F: "question", 0xA9: "copyright", 0x23: "numbersign", 0x20E3: "keycap", 0x200D: "zwj",
						  0xFE0F: "vs16", 0x2764: "heart", 0x1F600: "smile", 0x1F468: "man", 0x1F469: "woman", 0x1F46A: "family",
						  0x1F44D: "thumb", 0x1F3FD: "tone"}, uvs=[(0x2764, 0xFE0F, "heartColor")])
	fb.setupGlyf(glyphs)
	table = fb.font["glyf"]
	fb.setupHorizontalMetrics({name: (advance, getattr(table[name], "xMin", 0)) for name, advance in advances.items()})
	color_tables(fb, "Color Layers")
	fb.font["COLR"] = buildCOLR({
		"smile": [("square", RED), ("dot", BLUE)],
		"heartColor": [("square", GREEN)],
		"man": [("square", BLUE)],
		"woman": [("square", RED)],
		"couple": [("square", GREEN), ("dot", RED)],
		"thumb": [("square", YELLOW)],
		"thumbAlt": [("square", YELLOW), ("dot", BLUE)],
		"tone": [("dot", BROWN)],
		"thumbTone": [("square", BROWN)],
		"keycapHash": [("square", BLUE), ("dot", YELLOW)],
		"joinedWoman": [("square", GREEN)],
	}, version=0)
	fb.font["CPAL"] = buildCPAL([LAYER_COLORS])
	addOpenTypeFeaturesFromString(fb.font, """
languagesystem DFLT dflt;

table GDEF {
	GlyphClassDef [smile man woman couple family thumb thumbAlt thumbTone keycapHash joinedWoman heart heartColor copyright numbersign], , [tone], ;
} GDEF;

lookup Decompose {
	sub family by man zwj woman;
} Decompose;

lookup ThumbAlt {
	sub thumb by thumbAlt;
} ThumbAlt;

lookup ToneContext {
	sub thumb' lookup ThumbAlt tone;
} ToneContext;

lookup Ligatures {
	sub thumbAlt tone by thumbTone;
	sub man zwj woman by couple;
	sub numbersign vs16 keycap by keycapHash;
	sub zwj woman by joinedWoman;
} Ligatures;

feature ccmp {
	lookup Decompose;
	lookup ToneContext;
	lookup Ligatures;
} ccmp;

markClass tone <anchor 0 0> @TONE;

feature mark {
	pos base woman <anchor 300 700> mark @TONE;
} mark;

feature dist {
	pos man' 100 zwj smile;
} dist;

feature kern {
	pos man smile -150;
} kern;
""")
	fb.save(str(OUT / "ColorLayers.ttf"))


def png(width, height, rgba):
	raw = b"".join(b"\x00" + bytes(rgba[y * width * 4:(y + 1) * width * 4]) for y in range(height))

	def chunk(kind, data):
		return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

	header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
	return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def square_png(side, color):
	pixels = []
	for y in range(side):
		for x in range(side):
			if x == 0 or y == 0 or x == side - 1 or y == side - 1:
				pixels += [0, 0, 0, 0]
			else:
				pixels += [color[0], color[1], color[2], 128 if x == 1 and y == 1 else 255]
	return png(side, side, pixels)


def raw_table(tag, data):
	table = DefaultTable(tag)
	table.data = data
	return table


def strike_metrics(side):
	return struct.pack(">BBbbBbbB", side, side, 0, side * 3 // 4, side, 0, 0, side)


def build_cbdt(drawn):
	cbdt = bytearray(struct.pack(">HH", 3, 0))
	subtables = []
	for ppem, (index_format, image_format, color) in STRIKES.items():
		first, last = drawn[0], drawn[-1]
		image_data = len(cbdt)
		offsets = []
		for glyph in range(first, last + 1):
			offsets.append(len(cbdt) - image_data)
			if glyph not in drawn:
				continue
			data = square_png(ppem, color)
			if image_format == 17:
				cbdt += strike_metrics(ppem)[:5] + struct.pack(">I", len(data)) + data
			elif image_format == 18:
				cbdt += strike_metrics(ppem) + struct.pack(">I", len(data)) + data
			else:
				cbdt += struct.pack(">I", len(data)) + data
		offsets.append(len(cbdt) - image_data)
		header = struct.pack(">HHI", index_format, image_format, image_data)
		if index_format == 1:
			body = header + b"".join(struct.pack(">I", o) for o in offsets)
		elif index_format == 3:
			body = header + b"".join(struct.pack(">H", o) for o in offsets)
		else:
			sizes = {offsets[i + 1] - offsets[i] for i in range(len(offsets) - 1)} - {0}
			body = header + struct.pack(">I", sizes.pop()) + strike_metrics(ppem) + struct.pack(">I", len(drawn))
			body += b"".join(struct.pack(">H", g) for g in drawn)
		body += b"\x00" * (-len(body) % 4)
		subtables.append((ppem, first, last, body))
	cblc = bytearray(struct.pack(">HHI", 3, 0, len(subtables)))
	tail = bytearray()
	start = 8 + 48 * len(subtables)
	for ppem, first, last, body in subtables:
		array = struct.pack(">HHI", first, last, 8)
		line = struct.pack(">bbBbbbbbbbbb", ppem * 3 // 4, -(ppem // 4), ppem, 1, 0, 0, 0, 0, 0, 0, 0, 0)
		cblc += struct.pack(">IIII", start + len(tail), len(array) + len(body), 1, 0) + line + line
		cblc += struct.pack(">HHBBBb", first, last, ppem, ppem, 32, 1)
		tail += array + body
	return bytes(cblc + tail), bytes(cbdt)


def build_color_bitmaps():
	order = [".notdef", "space", "smile", "heart", "zwj", "man", "woman", "couple"]
	fb = FontBuilder(UPEM, isTTF=True)
	fb.setupGlyphOrder(order)
	fb.setupCharacterMap({0x20: "space", 0x1F600: "smile", 0x2764: "heart", 0x200D: "zwj", 0x1F468: "man", 0x1F469: "woman"})
	fb.setupGlyf({name: empty() for name in order})
	advances = {name: (COLOR_ADVANCE, 0) for name in order}
	advances.update({"space": (250, 0), "zwj": (0, 0)})
	fb.setupHorizontalMetrics(advances)
	color_tables(fb, "Color Bitmaps")
	addOpenTypeFeaturesFromString(fb.font, """
languagesystem DFLT dflt;
feature ccmp {
	sub man zwj woman by couple;
} ccmp;
""")
	cblc, cbdt = build_cbdt([order.index(name) for name in ("smile", "heart", "man", "woman", "couple")])
	fb.font["CBLC"] = raw_table("CBLC", cblc)
	fb.font["CBDT"] = raw_table("CBDT", cbdt)
	del fb.font["glyf"]
	del fb.font["loca"]
	fb.save(str(OUT / "ColorBitmaps.ttf"))


def build_sbix():
	order = [".notdef", "space", "smile", "grin"]
	fb = FontBuilder(UPEM, isTTF=True)
	fb.setupGlyphOrder(order)
	fb.setupCharacterMap({0x20: "space", 0x1F600: "smile", 0x1F601: "grin"})
	fb.setupGlyf({name: empty() for name in order})
	fb.setupHorizontalMetrics({name: (250 if name == "space" else COLOR_ADVANCE, 0) for name in order})
	color_tables(fb, "Sbix Bitmaps")
	side = 40
	records = [b"", b"", struct.pack(">hh4s", 0, -side // 4, b"png ") + square_png(side, (200, 0, 200)),
			   struct.pack(">hh4sH", 0, 0, b"dupe", order.index("smile"))]
	offsets = [4 + 4 * (len(order) + 1)]
	for record in records:
		offsets.append(offsets[-1] + len(record))
	strike = struct.pack(">HH", side, 72) + b"".join(struct.pack(">I", o) for o in offsets) + b"".join(records)
	fb.font["sbix"] = raw_table("sbix", struct.pack(">HHII", 1, 1, 1, 12) + strike)
	fb.save(str(OUT / "SbixBitmaps.ttf"))


def main():
	OUT.mkdir(parents=True, exist_ok=True)
	for name, weight, italic in [("Light", 300, False), ("Regular", 400, False), ("Medium", 500, False),
								 ("Bold", 700, False), ("Italic", 400, True), ("BoldItalic", 700, True)]:
		build(name, weight, italic, weight + (50 if italic else 0))

	build("WeightAxis", 100, False, 100, axes=[("wght", 100, 100, 900, "Weight")],
		  deltas={"I": [({"wght": (0.0, 1.0, 1.0)}, 800)]})
	build("ItalicAxis", 400, False, 400, axes=[("wght", 100, 400, 900, "Weight"), ("ital", 0, 0, 1, "Italic")],
		  deltas={"I": [({"wght": (-1.0, -1.0, 0.0)}, -300), ({"wght": (0.0, 1.0, 1.0)}, 500),
						({"ital": (0.0, 1.0, 1.0)}, 100)]})
	build("SlantAxis", 400, False, 400, axes=[("slnt", -20, 0, 0, "Slant")],
		  deltas={"I": [({"slnt": (-1.0, -1.0, 0.0)}, 200)]})
	build("OpticalSizeAxis", 400, False, 220, axes=[("opsz", 10, 10, 100, "Optical Size")],
		  deltas={"I": [({"opsz": (0.0, 1.0, 1.0)}, 180)]})
	build("Kerned", 400, False, 400, kerning={("I", "I"): -100})
	build_color_layers()
	build_color_bitmaps()
	build_sbix()
	print(f"wrote 14 fonts to {OUT}")


if __name__ == "__main__":
	main()
