using System;

using Shalltear.Interop;

namespace Shalltear.Conformance;

static class ImageTests {
	[ConformanceTest]
	internal static void GrayPNGHasItsDepth() {
		byte[] wide = new byte[3 * 2 * 2];
		for (int at = 0; at < 6; ++at) {
			BitConverter.TryWriteBytes(wide.AsSpan(at * 2, 2), (ushort)(at * 10000));
		}
		Check.True(ImageEncoding.EncodePNG(wide, new Vec2I(3, 2), ImagePixels.Gray16, out byte[] gray16), "Gray16");
		Check.Equal((byte)0x89, gray16[0]);
		Check.Equal((byte)16, gray16[24]);
		Check.Equal((byte)0, gray16[25]);
		Check.True(ImageEncoding.EncodePNG(new byte[6], new Vec2I(3, 2), ImagePixels.Gray8, out byte[] gray8), "Gray8");
		Check.Equal((byte)8, gray8[24]);
		Check.Equal((byte)0, gray8[25]);
		Check.True(!ImageEncoding.EncodePNG(new byte[5], new Vec2I(3, 2), ImagePixels.Gray8, out _), "5 bytes for 6 pixels");
	}
}

static class ImageProbe {
	[ConformanceTest]
	internal static void DecodesEncodedPNG() {
		ushort[] samples = new ushort[] { 0, 1, 255, 256, 40000, 65535 };
		byte[] wide = new byte[samples.Length * 2];
		Buffer.BlockCopy(samples, 0, wide, 0, wide.Length);
		Check.True(ImageEncoding.EncodePNG(wide, new Vec2I(3, 2), ImagePixels.Gray16, out byte[] png), "encode");
		if (!ImageEncoding.DecodePNG(png, ImagePixels.Gray16, out byte[] pixels, out Vec2I size)) {
			Check.Fail("no decoder");
		}
		Check.Fail(size.x + "x" + size.y + " " + (pixels.AsSpan().SequenceEqual(wide) ? "same" : "different"));
	}
}
