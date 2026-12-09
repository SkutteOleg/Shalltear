import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

import generate_notices

LINKED = {
	"c-mt": "musl (Emscripten's C library)",
	"clang_rt.builtins-mt": "compiler-rt builtins (LLVM, for the web)",
	"c++-mt-legacyexcept": "libc++ and libc++abi (LLVM, for the web)",
	"c++abi-mt-legacyexcept": "libc++ and libc++abi (LLVM, for the web)",
	"unwind-mt-legacyexcept": "libunwind (LLVM, for the web)",
	"dlmalloc-mt": "dlmalloc under CC0",
	"GL-mt-getprocaddr": "the canvas registry",
	"html5": "browser events",
	"sockets-mt": "sockets",
	"wasm_workers-mt": "wasm workers",
	"al": "Emscripten (runtime and system libraries)",
	"stubs": "Emscripten (runtime and system libraries)",
	"noexit": "Emscripten (runtime and system libraries)",
	"emcc-legacysjlj-mt": "Emscripten (runtime and system libraries)",
	"emdawnwebgpu": "Emdawnwebgpu (Dawn's webgpu.h for the web)",
}


SUBMODULES_CHECKED_OUT = (generate_notices.ROOT / generate_notices.FREETYPE_H).is_file()


def web_text():
	return generate_notices.emit(("runtime", "runtime-web"), "a web game", generate_notices.WEB_SCOPE_NOTE, "web")


class WebNoticesTest(unittest.TestCase):
	@unittest.skipUnless(SUBMODULES_CHECKED_OUT, "the notices read licenses from the submodules (not checked out)")
	def test_each_library_a_web_link_names_is_listed(self):
		text = web_text()
		for library, name in LINKED.items():
			self.assertIn(name, text, library)

	@unittest.skipUnless(SUBMODULES_CHECKED_OUT, "the notices read licenses from the submodules (not checked out)")
	def test_engine_components_of_a_web_build_are_listed(self):
		text = web_text()
		for name in ("FreeType", "stb_image", "miniaudio", "Opus (libopus)", "Box3D", "Inter", "GPU-Noise-Lib"):
			self.assertIn(name, text)
		for name in ("Vulkan Memory Allocator", "Vulkan-Headers", "Mbed TLS", "SPIRV-Cross", "mingw-w64", "bionic", "ufbx", "libc++.dll"):
			self.assertNotIn(name, text)

	@unittest.skipUnless(SUBMODULES_CHECKED_OUT, "the notices read licenses from the submodules (not checked out)")
	def test_apple_dependencies_are_in_committed_notices(self):
		full = generate_notices.FULL_OUTPUT.read_text(encoding="utf-8")
		runtime = generate_notices.RUNTIME_OUTPUT.read_text(encoding="utf-8")
		android = generate_notices.ANDROID_OUTPUT.read_text(encoding="utf-8")
		self.assertIn("Mbed TLS", full)
		self.assertIn("SPIRV-Cross", full)
		self.assertIn("Mbed TLS", runtime)
		self.assertNotIn("SPIRV-Cross", runtime)
		self.assertNotIn("Mbed TLS", android)

	def test_notice_of_another_version_fails(self):
		with mock.patch.object(generate_notices, "web_versions", return_value="0.0.0"):
			with self.assertRaises(SystemExit) as raised:
				generate_notices.emscripten_notice("LICENSE")
		self.assertIn("update_web_versions.py --notices", str(raised.exception.code))

	def test_missing_section_is_named(self):
		with self.assertRaises(SystemExit) as raised:
			generate_notices.emscripten_notice("system/lib/missing/LICENSE.TXT")
		self.assertIn("no section for system/lib/missing/LICENSE.TXT", str(raised.exception.code))

	@unittest.skipUnless(sys.platform == "win32" and (generate_notices.ROOT / "External" / "Prebuilt" / "llvm-mingw" / ".fetched").is_file(),
						 "the notices read the Windows toolchain's licenses, fetched on a Windows host")
	def test_committed_notices_are_current(self):
		script = Path(generate_notices.__file__).resolve()
		result = subprocess.run([sys.executable, str(script), "--check"], capture_output=True, text=True)
		self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


class ValidationLayerNoticeTest(unittest.TestCase):
	def test_notice_of_the_listed_version_is_read(self):
		with mock.patch.object(generate_notices, "android_versions", return_value=generate_notices.VALIDATION_LAYER_NOTICE_VERSION):
			text = generate_notices.validation_layer_notice()
		self.assertIn("Redistributions in binary form must reproduce", text)

	def test_notice_of_another_version_fails(self):
		with mock.patch.object(generate_notices, "android_versions", return_value="0.0.0.0"):
			with self.assertRaises(SystemExit) as raised:
				generate_notices.validation_layer_notice()
		self.assertIn("vulkan-sdk-0.0.0.0", str(raised.exception.code))


if __name__ == "__main__":
	unittest.main()
