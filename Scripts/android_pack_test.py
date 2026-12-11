import contextlib
import io
import shutil
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

import android_pack

VERSIONS = {
	"minAPI": 33,
	"abis": ["arm64-v8a", "x86_64"],
	"ndk": {"version": "30.0.100"},
	"llvm": {"version": "23.1.1", "url": "https://example.invalid/llvm-project-23.1.1.src.tar.xz", "sha256": "00"},
}


class RecipeTest(unittest.TestCase):

	def test_marker_has_the_llvm_ndk_and_recipe_versions(self):
		self.assertEqual(android_pack.pack_version(VERSIONS), f"23.1.1-30.0.100-{android_pack.RECIPE_REVISION}")
		self.assertNotEqual(android_pack.pack_version(dict(VERSIONS, llvm={"version": "23.1.2"})), android_pack.pack_version(VERSIONS))
		self.assertNotEqual(android_pack.pack_version(dict(VERSIONS, ndk={"version": "30.0.200"})), android_pack.pack_version(VERSIONS))
		with mock.patch.object(android_pack, "RECIPE_REVISION", android_pack.RECIPE_REVISION + 1):
			self.assertTrue(android_pack.pack_version(VERSIONS).endswith(f"-{android_pack.RECIPE_REVISION}"))

	def test_triple_has_the_minimum_api(self):
		self.assertEqual(android_pack.triple("arm64-v8a", 33), "aarch64-linux-android33")
		self.assertEqual(android_pack.triple("x86_64", 33), "x86_64-linux-android33")

	def test_unwinder_is_told_bionic_has_no_pthread_library(self):
		self.assertIn("-DLIBUNWIND_HAS_PTHREAD_LIB=OFF", android_pack.runtimes_options())

	def test_library_has_the_engines_namespace(self):
		self.assertIn("-DLIBCXX_ABI_NAMESPACE=__slt1", android_pack.runtimes_options())

	def test_runtimes_are_compiled_for_the_minimum_api(self):
		options = android_pack.common_options(Path("prebuilt"), VERSIONS, "arm64-v8a", Path("out"), Path("work"))
		self.assertIn("-DCMAKE_CXX_COMPILER_TARGET=aarch64-linux-android33", options)
		self.assertIn("-DANDROID_NATIVE_API_LEVEL=33", options)
		self.assertIn("-DCMAKE_POSITION_INDEPENDENT_CODE=ON", options)

	def test_host_paths_are_mapped_out_of_each_language(self):
		options = android_pack.common_options(Path("prebuilt"), VERSIONS, "x86_64", Path("out"), Path("some") / "work")
		for language in ("C", "CXX", "ASM"):
			self.assertIn(f"-DCMAKE_{language}_FLAGS=-ffile-prefix-map=some/work=.", options)

	def test_sysroot_uses_host_tag(self):
		expected = Path("prebuilt") / "android" / "ndk" / "30.0.100" / "toolchains" / "llvm" / "prebuilt" / android_pack.HOST_TAG / "sysroot"
		self.assertEqual(android_pack.sysroot_dir(Path("prebuilt"), VERSIONS), expected)
		if android_pack.HOST_IS_MACOS:
			self.assertEqual(android_pack.HOST_TAG, "darwin-x86_64")

	def test_abi_outside_the_engines_is_refused(self):
		with self.assertRaisesRegex(RuntimeError, "'armeabi-v7a' isn't an Android ABI of this engine"):
			android_pack.build(Path("nowhere"), dict(VERSIONS, abis=["armeabi-v7a"]), None, Path("clang"))

	def test_source_filter_drops_tests_and_keeps_their_configs(self):
		self.assertTrue(android_pack.wanted_source("libcxx/include/vector"))
		self.assertTrue(android_pack.wanted_source("libcxx/test/configs/cmake-bridge.cfg.in"))
		self.assertTrue(android_pack.wanted_source("llvm/cmake/modules/HandleLLVMOptions.cmake"))
		self.assertTrue(android_pack.wanted_source("libcxx/docs/conf.py"))
		self.assertFalse(android_pack.wanted_source("libcxx/test/std/containers/vector.pass.cpp"))
		self.assertFalse(android_pack.wanted_source("llvm/lib/Support/APInt.cpp"))
		self.assertFalse(android_pack.wanted_source("clang/lib/Sema/Sema.cpp"))


class OutputTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)

	def test_generated_headers_get_line_feeds(self):
		include = self.root / "include" / "c++" / "v1"
		include.mkdir(parents=True)
		(include / "__config_site").write_bytes(b"#define A 1\r\n#define B 2\r\n")
		(include / "vector").write_bytes(b"// copied\n")
		android_pack.use_line_feeds(self.root / "include")
		self.assertEqual((include / "__config_site").read_bytes(), b"#define A 1\n#define B 2\n")
		self.assertEqual((include / "vector").read_bytes(), b"// copied\n")

	def test_archive_with_the_work_folder_in_it_is_caught(self):
		work = self.root / "pack" / ".build"
		clean = self.root / "clean.a"
		clean.write_bytes(b"!<arch>\n./source/libunwind/src/Unwind.cpp")
		dirty = self.root / "dirty.a"
		dirty.write_bytes(b"!<arch>\n" + android_pack._forward(work).encode() + b"/source/libunwind/src/Unwind.cpp")
		self.assertFalse(android_pack.has_host_path(clean, work))
		self.assertTrue(android_pack.has_host_path(dirty, work))


class BuildTest(unittest.TestCase):

	def setUp(self):
		self.prebuilt = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.prebuilt, True)
		self.resource = self.prebuilt / "llvm-mingw" / "lib" / "clang" / "23"
		self.clang = self.prebuilt / "llvm-mingw" / "bin" / "clang"

	def put_pack(self):
		for abi in VERSIONS["abis"]:
			library = android_pack.pack_dir(self.prebuilt) / abi / "lib"
			(library / "linux").mkdir(parents=True)
			(library / "linux" / android_pack.builtins_name(abi)).write_bytes(b"builtins " + abi.encode())
			(library / "libunwind.a").write_bytes(b"unwinder " + abi.encode())
		(android_pack.pack_dir(self.prebuilt) / ".fetched").write_text(android_pack.pack_version(VERSIONS) + "\n", encoding="utf-8")

	def run_build(self, fetch_archive=None):
		answer = types.SimpleNamespace(stdout=str(self.resource) + "\n", returncode=0)
		with mock.patch.object(android_pack.subprocess, "run", lambda *args, **kwargs: answer), contextlib.redirect_stdout(io.StringIO()):
			android_pack.build(self.prebuilt, VERSIONS, fetch_archive, self.clang)

	def test_current_pack_is_not_built_again(self):
		self.put_pack()
		self.run_build(lambda *args: self.fail("the source was fetched"))

	def test_resource_files_land_where_clang_looks(self):
		self.put_pack()
		self.run_build()
		linux = self.resource / "lib" / "linux"
		self.assertEqual((linux / "libclang_rt.builtins-aarch64-android.a").read_bytes(), b"builtins arm64-v8a")
		self.assertEqual((linux / "libclang_rt.builtins-x86_64-android.a").read_bytes(), b"builtins x86_64")
		self.assertEqual((linux / "aarch64" / "libunwind.a").read_bytes(), b"unwinder arm64-v8a")
		self.assertEqual((linux / "x86_64" / "libunwind.a").read_bytes(), b"unwinder x86_64")

	def test_resource_files_follow_a_fetched_toolchain(self):
		self.put_pack()
		self.run_build()
		shutil.rmtree(self.resource)
		self.run_build()
		self.assertTrue((self.resource / "lib" / "linux" / "aarch64" / "libunwind.a").is_file())

	def test_stale_marker_needs_the_sysroot(self):
		self.put_pack()
		(android_pack.pack_dir(self.prebuilt) / ".fetched").write_text("23.1.0-30.0.100-1\n", encoding="utf-8")
		with self.assertRaisesRegex(RuntimeError, "no Android sysroot at .*fetch_prebuilt.py --android"):
			self.run_build(lambda *args: self.fail("the source was fetched"))


if __name__ == "__main__":
	unittest.main()
