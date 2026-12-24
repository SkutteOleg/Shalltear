#!/usr/bin/env python3
"""Writes the engine's default terrain layer EngineAssets/Terrain/Default.slterrainlayer + its color/normal/mask textures (a 2 tone grid with grooves, drawn by this script).

--check compares the output folder with what this script writes (changes nothing).
"""
import argparse
import json
import math
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "EngineAssets" / "Terrain"

SIDE = 256
CELLS = 4
GROOVE = 6.0
STRENGTH = 3.0
TONES = ((132, 138, 120), (114, 120, 104))

LAYER_ID = "5d3f1e0a7c2b4986-a1e4c7d20b9f3e65"
TEXTURES = (
	("DefaultColor.png", "8c2e6a41f0d35b97-3b7d91e4c06a2f58", {"sRGB": True, "textureType": "default"}),
	("DefaultNormal.png", "e61b04d97a3c58f2-94a0d3c71e6b2f85", {"sRGB": False, "textureType": "normalMap"}),
	("DefaultMask.png", "27f9c3a5e8b14d60-c5e2a7f3091d4b86", {"sRGB": False, "textureType": "default"}),
)

TEXTURE_TYPE = "db8073543591287c"
LAYER_TYPE = "b595fc4008a69fc3"


def png(width, height, rows):
	raw = b"".join(b"\x00" + bytes(row) for row in rows)

	def chunk(tag, data):
		body = struct.pack(">I", len(data)) + tag + data
		return body + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

	header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
	return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def smoothstep(edge, value):
	t = min(max(value / edge, 0.0), 1.0)
	return t * t * (3.0 - 2.0 * t)


def height(x, y):
	cell = SIDE / CELLS
	across = (x + 0.5) % cell
	down = (y + 0.5) % cell
	border = min(across, cell - across, down, cell - down)
	return smoothstep(GROOVE, border)


def byte(value):
	return int(min(max(round(value * 255.0), 0), 255))


def textures():
	heights = [[height(x, y) for x in range(SIDE)] for y in range(SIDE)]
	color, normal, mask = [], [], []
	cell = SIDE // CELLS
	for y in range(SIDE):
		color_row, normal_row, mask_row = [], [], []
		for x in range(SIDE):
			h = heights[y][x]
			tone = TONES[(x // cell + y // cell) % 2]
			shade = 0.82 + 0.18 * h
			color_row += [int(round(channel * shade)) for channel in tone] + [255]
			du = (heights[y][(x + 1) % SIDE] - heights[y][(x - 1) % SIDE]) * 0.5 * STRENGTH
			dv = (heights[(y + 1) % SIDE][x] - heights[(y - 1) % SIDE][x]) * 0.5 * STRENGTH
			length = math.sqrt(du * du + dv * dv + 1.0)
			normal_row += [byte(-du / length * 0.5 + 0.5), byte(dv / length * 0.5 + 0.5), byte(1.0 / length * 0.5 + 0.5), 255]
			mask_row += [0, byte(0.7 + 0.3 * h), byte(h), byte(0.6 + 0.4 * h)]
		color.append(color_row)
		normal.append(normal_row)
		mask.append(mask_row)
	return color, normal, mask


def document(value):
	return json.dumps(value, indent="\t") + "\n"


def texture_meta(asset_id, settings):
	full = {
		"sRGB": settings["sRGB"],
		"generateMips": True,
		"filter": "trilinear",
		"addressMode": "repeat",
		"anisoLevel": 16,
		"shape": "2d",
		"cubeFaceSize": 0,
		"convolveIBL": False,
		"columns": 1,
		"rows": 1,
		"textureType": settings["textureType"],
		"compression": "highQuality",
		"pixelsPerUnit": 100,
	}
	return document({"assetId": asset_id, "type": TEXTURE_TYPE, "importer": {"type": TEXTURE_TYPE, "settings": full}})


def handle(asset_id):
	return {"_handle": True, "pointeeType": "TextureAsset", "assetId": asset_id}


def layer_document():
	return document({
		"_type": "TerrainLayer",
		"assetId": "0000000000000000-0000000000000000",
		"virtualPath": "",
		"color": handle(TEXTURES[0][1]),
		"normal": handle(TEXTURES[1][1]),
		"mask": handle(TEXTURES[2][1]),
		"tint": [1, 1, 1, 1],
		"normalScale": 1,
		"metallic": 0,
		"smoothness": 0.3,
		"size": [4, 4],
		"offset": [0, 0],
		"triplanar": False,
		"heightBias": 0,
		"surface": "",
	})


def files():
	color, normal, mask = textures()
	out = {}
	for (name, asset_id, settings), rows in zip(TEXTURES, (color, normal, mask)):
		out[name] = png(SIDE, SIDE, rows)
		out[name + ".meta"] = texture_meta(asset_id, settings).encode("utf-8")
	out["Default.slterrainlayer"] = layer_document().encode("utf-8")
	out["Default.slterrainlayer.meta"] = document({"assetId": LAYER_ID, "type": LAYER_TYPE, "importer": {"type": LAYER_TYPE, "settings": {}}}).encode("utf-8")
	return out


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--out", type=Path, default=OUT)
	parser.add_argument("--check", action="store_true")
	args = parser.parse_args(argv)
	written = files()
	if args.check:
		stale = [name for name, data in written.items() if not (args.out / name).is_file() or (args.out / name).read_bytes() != data]
		for name in stale:
			print(f"{args.out / name} differs from what make_terrain_layer.py writes")
		return 1 if stale else 0
	args.out.mkdir(parents=True, exist_ok=True)
	for name, data in written.items():
		(args.out / name).write_bytes(data)
	print(f"wrote {len(written)} files to {args.out}")
	return 0


if __name__ == "__main__":
	sys.exit(main())
