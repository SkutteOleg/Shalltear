#!/usr/bin/env python3
import importlib.util
import json
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("make_terrain_brushes", HERE / "make_terrain_brushes.py")
make_terrain_brushes = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(make_terrain_brushes)

DISCS = ("Soft Disc", "Medium Disc", "Hard Disc")
MASKS = ("Noise", "Noise Large", "Ridges", "Splat", "Cracks", "Stone")


def gray_pixels(data):
	width, height, depth, color = struct.unpack(">IIBB", data[16:26])
	at = 8
	compressed = b""
	while at < len(data):
		length = struct.unpack(">I", data[at:at + 4])[0]
		tag = data[at + 4:at + 8]
		if tag == b"IDAT":
			compressed += data[at + 8:at + 8 + length]
		at += 12 + length
	raw = zlib.decompress(compressed)
	stride = width + 1
	return width, height, depth, color, [raw[row * stride + 1:(row + 1) * stride] for row in range(height)]


class MakeTerrainBrushesTest(unittest.TestCase):
	def test_committed_files_match_the_script(self):
		self.assertEqual(make_terrain_brushes.main(["--check"]), 0)

	def test_writes_into_an_empty_folder(self):
		with tempfile.TemporaryDirectory() as folder:
			self.assertEqual(make_terrain_brushes.main(["--out", folder]), 0)
			names = sorted(path.name for path in Path(folder).iterdir())
			self.assertEqual(len(names), 30)
			self.assertEqual(make_terrain_brushes.main(["--out", folder, "--check"]), 0)
			(Path(folder) / "Stone.png").write_bytes(b"")
			self.assertEqual(make_terrain_brushes.main(["--out", folder, "--check"]), 1)

	def test_masks_are_gray_and_span_the_range(self):
		files = make_terrain_brushes.files()
		for name in MASKS:
			width, height, depth, color, rows = gray_pixels(files[name + ".png"])
			self.assertEqual((width, height, depth, color), (256, 256, 8, 0), name)
			values = [value for row in rows for value in row]
			self.assertEqual((min(values), max(values)), (0, 255), name)
			self.assertGreater(len(set(values)), 64, name)

	def test_brushes_point_at_their_masks(self):
		files = make_terrain_brushes.files()
		for name in DISCS:
			brush = json.loads(files[name + ".slterrainbrush"])
			self.assertEqual(brush["_type"], "TerrainBrush")
			self.assertEqual(brush["mask"]["assetId"], make_terrain_brushes.NO_ASSET, name)
		for name in MASKS:
			brush = json.loads(files[name + ".slterrainbrush"])
			texture = json.loads(files[name + ".png.meta"])
			self.assertEqual(brush["mask"]["assetId"], texture["assetId"], name)
			self.assertFalse(texture["importer"]["settings"]["sRGB"], name)

	def test_ids_are_distinct(self):
		files = make_terrain_brushes.files()
		ids = [json.loads(data)["assetId"] for name, data in files.items() if name.endswith(".meta")]
		self.assertEqual(len(ids), 15)
		self.assertEqual(len(set(ids)), 15)


if __name__ == "__main__":
	sys.exit(unittest.main())
