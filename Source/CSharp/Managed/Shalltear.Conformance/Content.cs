using System;
using System.IO;

using Shalltear.Interop;

namespace Shalltear.Conformance;

static class ContentTests {
	static string ProcessFileName() {
		string? process = Environment.ProcessPath;
		Check.True(process != null, "process path");
		return Path.GetFileName(process!);
	}

	[ConformanceTest]
	internal static void ContentOpensUnderTheExecutableFolder() {
		string name = ProcessFileName();
		using FileReader reader = new();
		Check.True(reader.OpenContent(name), "opened");
		long length = new FileInfo(Environment.ProcessPath!).Length;
		Check.Equal((ulong)length, reader.Size);
		using FileReader missing = new();
		Check.True(!missing.OpenContent("no-such-content.bin"), "missing file refused");
		Check.True(!missing.IsOpen, "missing file closed");
	}

	[ConformanceTest]
	internal static void PackageMountTakesTheReader() {
		using FileReader reader = new();
		Check.True(reader.OpenContent(ProcessFileName()), "opened");
		Check.True(!AssetDatabase.MountPackage(reader, "not-a-package", out string error), "executable refused");
		Check.True(error.Length > 0, "error text");
		Check.True(!reader.IsOpen, "reader taken");
	}

	[ConformanceTest]
	internal static void CookWriterCarriesFamilyAndReferences() {
		U8List bytes = new();
		PakStringPool strings = new();
		CookWriter writer = CookWriter.Create(bytes, strings);
		Check.Equal(TextureFamily.Desktop, writer.TextureFamily);
		writer.TextureFamily = TextureFamily.Mobile;
		Check.Equal(TextureFamily.Mobile, writer.TextureFamily);
		Check.True(!writer.ReferencesNotedOnly, "loads followed");
		writer.ReferencesNotedOnly = true;
		Check.True(writer.ReferencesNotedOnly, "noted only");
		GC.KeepAlive(bytes);
		GC.KeepAlive(strings);
	}
}
