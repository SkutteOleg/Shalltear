#!/usr/bin/env python3
"""Writes the engine's terrain brushes to EngineAssets/Terrain/Brushes (3 discs + 6 masks drawn by this script from functions).

--check compares the output folder with what this script writes (changes nothing).
"""
import argparse
import functools
import json
import math
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "EngineAssets" / "Terrain" / "Brushes"

SIDE = 256
TEXTURE_TYPE = "db8073543591287c"
BRUSH_TYPE = "c29504769d60794e"
NO_ASSET = "0000000000000000-0000000000000000"
NO_TYPE = "0000000000000000"


def fnv(text):
	value = 0xCBF29CE484222325
	for byte in text.encode("utf-8"):
		value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
	return value


def asset_id(name):
	return f"{fnv('terrain brush/' + name):016x}-{fnv(name + '/terrain brush'):016x}"


def png(width, height, rows):
	raw = b"".join(b"\x00" + bytes(row) for row in rows)

	def chunk(tag, data):
		body = struct.pack(">I", len(data)) + tag + data
		return body + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

	header = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
	return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def mix(value):
	value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
	value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
	return value ^ (value >> 31)


@functools.lru_cache(maxsize=None)
def lattice(x, y, seed):
	return (mix(fnv(f"{seed}:{x}:{y}")) >> 11) / float(1 << 53)


def smooth(t):
	return t * t * (3.0 - 2.0 * t)


def value_noise(x, y, seed, period):
	x0 = math.floor(x)
	y0 = math.floor(y)
	tx = smooth(x - x0)
	ty = smooth(y - y0)
	a = lattice(x0 % period, y0 % period, seed)
	b = lattice((x0 + 1) % period, y0 % period, seed)
	c = lattice(x0 % period, (y0 + 1) % period, seed)
	d = lattice((x0 + 1) % period, (y0 + 1) % period, seed)
	return (a + (b - a) * tx) * (1.0 - ty) + (c + (d - c) * tx) * ty


def fbm(u, v, seed, frequency, octaves):
	total = 0.0
	weight = 0.5
	norm = 0.0
	for octave in range(octaves):
		cells = frequency << octave
		total += weight * value_noise(u * cells, v * cells, seed + octave, cells)
		norm += weight
		weight *= 0.5
	return total / norm


def cells(u, v, seed, count):
	x = u * count
	y = v * count
	cx = math.floor(x)
	cy = math.floor(y)
	first = second = 9.0
	for dy in (-1, 0, 1):
		for dx in (-1, 0, 1):
			gx = cx + dx
			gy = cy + dy
			px = gx + lattice(gx % count, gy % count, seed)
			py = gy + lattice(gx % count, gy % count, seed + 101)
			distance = math.hypot(x - px, y - py)
			if distance < first:
				first, second = distance, first
			elif distance < second:
				second = distance
	return first, second


def clamp01(value):
	return min(max(value, 0.0), 1.0)


def noise(u, v):
	return fbm(u, v, 11, 4, 4)


def noise_large(u, v):
	return fbm(u, v, 23, 2, 3)


def ridges(u, v):
	return 1.0 - abs(fbm(u, v, 37, 3, 4) * 2.0 - 1.0)


def splat(u, v):
	dx = u - 0.5
	dy = v - 0.5
	angle = math.atan2(dy, dx) / (2.0 * math.pi) + 0.5
	reach = 0.18 + 0.22 * value_noise(angle * 7.0, 0.5, 53, 7) + 0.08 * value_noise(angle * 23.0, 0.5, 59, 23)
	return clamp01((reach - math.hypot(dx, dy)) * 20.0)


def cracks(u, v):
	first, second = cells(u, v, 71, 6)
	return clamp01(1.0 - (second - first) * 8.0)


def stone(u, v):
	first, _ = cells(u, v, 89, 5)
	return clamp01(1.0 - first * 1.6)


MASKS = (
	("Noise", noise),
	("Noise Large", noise_large),
	("Ridges", ridges),
	("Splat", splat),
	("Cracks", cracks),
	("Stone", stone),
)


def key(time, value, tangent=0):
	return {
		"_type": "Keyframe",
		"time": time,
		"value": value,
		"inTangent": tangent,
		"outTangent": tangent,
		"inTangentMode": "Free",
		"outTangentMode": "Free",
		"broken": False,
	}


SOFT = [key(0, 1), key(1, 0)]
MEDIUM = [key(0, 1), key(0.5, 0.85, -0.9), key(1, 0)]
HARD = [key(0, 1), key(0.8, 1), key(1, 0)]

DISCS = (("Soft Disc", SOFT), ("Medium Disc", MEDIUM), ("Hard Disc", HARD))


def mask_rows(function):
	values = [[function((x + 0.5) / SIDE, (y + 0.5) / SIDE) for x in range(SIDE)] for y in range(SIDE)]
	low = min(min(row) for row in values)
	high = max(max(row) for row in values)
	span = high - low if high > low else 1.0
	return [[int(round(clamp01((value - low) / span) * 255.0)) for value in row] for row in values]


def document(value):
	return json.dumps(value, indent="\t") + "\n"


def texture_meta(name):
	settings = {
		"sRGB": False,
		"generateMips": True,
		"filter": "trilinear",
		"addressMode": "clamp",
		"anisoLevel": 16,
		"shape": "2d",
		"cubeFaceSize": 0,
		"convolveIBL": False,
		"columns": 1,
		"rows": 1,
		"textureType": "default",
		"compression": "none",
		"pixelsPerUnit": 100,
	}
	return document({"assetId": asset_id(name + ".png"), "type": TEXTURE_TYPE, "importer": {"type": TEXTURE_TYPE, "settings": settings}})


def brush_document(mask, falloff):
	return document({
		"_type": "TerrainBrush",
		"assetId": NO_ASSET,
		"virtualPath": "",
		"mask": {"_handle": True, "pointeeType": "TextureAsset" if mask else NO_TYPE, "assetId": mask or NO_ASSET},
		"falloff": {"_type": "AnimationCurve", "keys": falloff, "preWrapMode": "Clamp", "postWrapMode": "Clamp"},
		"radiusScale": 1,
		"remapMin": 0,
		"remapMax": 1,
		"invert": False,
		"spacing": 0.25,
		"rotation": 0,
		"randomRotation": False,
		"followPath": False,
	})


def brush_meta(name):
	return document({"assetId": asset_id(name + ".slterrainbrush"), "type": BRUSH_TYPE, "importer": {"type": BRUSH_TYPE, "settings": {}}})


@functools.lru_cache(maxsize=1)
def drawn():
	out = {}
	for name, falloff in DISCS:
		out[name + ".slterrainbrush"] = brush_document(None, falloff).encode("utf-8")
		out[name + ".slterrainbrush.meta"] = brush_meta(name).encode("utf-8")
	for name, function in MASKS:
		out[name + ".png"] = png(SIDE, SIDE, mask_rows(function))
		out[name + ".png.meta"] = texture_meta(name).encode("utf-8")
		out[name + ".slterrainbrush"] = brush_document(asset_id(name + ".png"), SOFT).encode("utf-8")
		out[name + ".slterrainbrush.meta"] = brush_meta(name).encode("utf-8")
	return out


def files():
	return dict(drawn())


def main(argv=None):
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--out", type=Path, default=OUT)
	parser.add_argument("--check", action="store_true")
	args = parser.parse_args(argv)
	written = files()
	if args.check:
		stale = [name for name, data in written.items() if not (args.out / name).is_file() or (args.out / name).read_bytes() != data]
		for name in stale:
			print(f"{args.out / name} differs from what make_terrain_brushes.py writes")
		return 1 if stale else 0
	args.out.mkdir(parents=True, exist_ok=True)
	for name, data in written.items():
		(args.out / name).write_bytes(data)
	print(f"wrote {len(written)} files to {args.out}")
	return 0


if __name__ == "__main__":
	sys.exit(main())
