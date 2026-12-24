#!/usr/bin/env python3
import importlib.util
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("make_terrain_layer", HERE / "make_terrain_layer.py")
make_terrain_layer = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(make_terrain_layer)


def png_pixels(data):
	width, height = struct.unpack(">II", data[16:24])
	at = 8
	compressed = b""
	while at < len(data):
		length = struct.unpack(">I", data[at:at + 4])[0]
		tag = data[at + 4:at + 8]
		if tag == b"IDAT":
			compressed += data[at + 8:at + 8 + length]
		at += 12 + length
	raw = zlib.decompress(compressed)
	stride = width * 4 + 1
	return width, height, [raw[row * stride + 1:(row + 1) * stride] for row in range(height)]


class MakeTerrainLayerTest(unittest.TestCase):
	def test_committed_files_match_the_script(self):
		self.assertEqual(make_terrain_layer.main(["--check"]), 0)

	def test_writes_into_an_empty_folder(self):
		with tempfile.TemporaryDirectory() as folder:
			self.assertEqual(make_terrain_layer.main(["--out", folder]), 0)
			names = sorted(path.name for path in Path(folder).iterdir())
			self.assertEqual(len(names), 8)
			self.assertEqual(make_terrain_layer.main(["--out", folder, "--check"]), 0)
			(Path(folder) / "DefaultMask.png").write_bytes(b"")
			self.assertEqual(make_terrain_layer.main(["--out", folder, "--check"]), 1)

	def test_cells_take_two_tones_and_darker_grooves(self):
		files = make_terrain_layer.files()
		width, height, rows = png_pixels(files["DefaultColor.png"])
		self.assertEqual((width, height), (256, 256))
		centers = {tuple(rows[32][32 * 4:32 * 4 + 3]), tuple(rows[32][96 * 4:96 * 4 + 3])}
		self.assertEqual(centers, {(132, 138, 120), (114, 120, 104)})
		self.assertLess(rows[32][0], rows[32][32 * 4])

	def test_flat_cells_have_flat_normals(self):
		width, _, rows = png_pixels(make_terrain_layer.files()["DefaultNormal.png"])
		self.assertEqual(tuple(rows[32][32 * 4:32 * 4 + 3]), (128, 128, 255))
		self.assertNotEqual(tuple(rows[32][2 * 4:2 * 4 + 3]), (128, 128, 255))
		self.assertEqual(width, 256)


if __name__ == "__main__":
	sys.exit(unittest.main())
