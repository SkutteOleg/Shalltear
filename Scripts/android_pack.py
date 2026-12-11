import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

PACK_NAME = "pack"

# bump when an option/layout below changes
RECIPE_REVISION = 1

ABIS = {
	"arm64-v8a": ("aarch64", "Arch-arm64.cmake"),
	"x86_64": ("x86_64", "Arch-x86_64.cmake"),
}

SOURCE_FOLDERS = ("cmake", "compiler-rt", "libc", "libcxx", "libcxxabi", "libunwind", "llvm/cmake", "runtimes", "third-party")
SKIPPED_PARTS = ("/test/", "/unittests/", "/benchmarks/", "/www/")
KEPT_PARTS = ("/test/configs/",)

HOST_IS_WINDOWS = os.name == "nt"
HOST_IS_MACOS = sys.platform == "darwin"
EXE = ".exe" if HOST_IS_WINDOWS else ""
HOST_TAG = "windows-x86_64" if HOST_IS_WINDOWS else ("darwin-x86_64" if HOST_IS_MACOS else "linux-x86_64")


def android_dir(prebuilt_dir):
	return Path(prebuilt_dir) / "android"


def pack_dir(prebuilt_dir):
	return android_dir(prebuilt_dir) / PACK_NAME


def sysroot_dir(prebuilt_dir, versions):
	return android_dir(prebuilt_dir) / "ndk" / versions["ndk"]["version"] / "toolchains" / "llvm" / "prebuilt" / HOST_TAG / "sysroot"


def pack_version(versions):
	return f"{versions['llvm']['version']}-{versions['ndk']['version']}-{RECIPE_REVISION}"


def is_current(prebuilt_dir, versions):
	marker = pack_dir(prebuilt_dir) / ".fetched"
	return marker.exists() and marker.read_text(encoding="utf-8").strip() == pack_version(versions)


def architecture(abi):
	if abi not in ABIS:
		raise RuntimeError(f"'{abi}' isn't an Android ABI of this engine ({', '.join(ABIS)})")
	return ABIS[abi][0]


def triple(abi, api):
	return f"{architecture(abi)}-linux-android{api}"


def builtins_name(abi):
	return f"libclang_rt.builtins-{architecture(abi)}-android.a"


def _forward(path):
	return str(path).replace("\\", "/")


def common_options(prebuilt_dir, versions, abi, install, work):
	tools = Path(prebuilt_dir) / "llvm-mingw" / "bin"
	target = triple(abi, versions["minAPI"])
	# runtimes' __FILE__ strings should not put host paths into games
	prefix_map = f"-ffile-prefix-map={_forward(work)}=."
	return [
		"-G", "Ninja",
		"-DCMAKE_MAKE_PROGRAM=" + _forward(Path(prebuilt_dir) / "ninja" / ("ninja" + EXE)),
		"-DCMAKE_BUILD_TYPE=Release",
		"-DCMAKE_C_COMPILER=" + _forward(tools / ("clang" + EXE)),
		"-DCMAKE_CXX_COMPILER=" + _forward(tools / ("clang++" + EXE)),
		"-DCMAKE_ASM_COMPILER=" + _forward(tools / ("clang" + EXE)),
		"-DCMAKE_AR=" + _forward(tools / ("llvm-ar" + EXE)),
		"-DCMAKE_RANLIB=" + _forward(tools / ("llvm-ranlib" + EXE)),
		"-DCMAKE_SYSROOT=" + _forward(sysroot_dir(prebuilt_dir, versions)),
		"-DCMAKE_C_COMPILER_TARGET=" + target,
		"-DCMAKE_CXX_COMPILER_TARGET=" + target,
		"-DCMAKE_ASM_COMPILER_TARGET=" + target,
		"-DCMAKE_C_COMPILER_WORKS=ON",
		"-DCMAKE_CXX_COMPILER_WORKS=ON",
		"-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY",
		"-DCMAKE_INSTALL_PREFIX=" + _forward(install),
		"-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
		"-DCMAKE_C_FLAGS=" + prefix_map,
		"-DCMAKE_CXX_FLAGS=" + prefix_map,
		"-DCMAKE_ASM_FLAGS=" + prefix_map,
		f"-DANDROID_NATIVE_API_LEVEL={versions['minAPI']}",
		"-DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=OFF",
	]


def builtins_options():
	return [
		"-DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON",
		"-DCOMPILER_RT_BAREMETAL_BUILD=OFF",
		"-DCOMPILER_RT_BUILD_BUILTINS=ON",
		"-DCOMPILER_RT_USE_BUILTINS_LIBRARY=ON",
	]


def runtimes_options():
	return [
		"-DLLVM_ENABLE_RUNTIMES=libunwind;libcxxabi;libcxx",
		"-DLLVM_INCLUDE_TESTS=OFF",
		"-DLIBUNWIND_ENABLE_SHARED=OFF",
		"-DLIBUNWIND_HIDE_SYMBOLS=ON",
		"-DLIBUNWIND_USE_COMPILER_RT=ON",
		"-DLIBUNWIND_INCLUDE_TESTS=OFF",
		# bionic has no libpthread (lld fails on libunwind's pragma)
		"-DLIBUNWIND_HAS_PTHREAD_LIB=OFF",
		"-DLIBCXXABI_ENABLE_SHARED=OFF",
		"-DLIBCXXABI_USE_LLVM_UNWINDER=ON",
		"-DLIBCXXABI_USE_COMPILER_RT=ON",
		"-DLIBCXXABI_ENABLE_STATIC_UNWINDER=ON",
		"-DLIBCXXABI_HERMETIC_STATIC_LIBRARY=ON",
		"-DLIBCXXABI_INCLUDE_TESTS=OFF",
		"-DLIBCXX_ENABLE_SHARED=OFF",
		"-DLIBCXX_USE_COMPILER_RT=ON",
		"-DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON",
		"-DLIBCXX_HERMETIC_STATIC_LIBRARY=ON",
		# archive built with NDK's libc++ should fail to link
		"-DLIBCXX_ABI_NAMESPACE=__slt1",
		"-DLIBCXX_STATIC_OUTPUT_NAME=c++",
		"-DLIBCXX_INCLUDE_TESTS=OFF",
		"-DLIBCXX_INCLUDE_BENCHMARKS=OFF",
	]


def wanted_source(relative):
	if not any(relative == folder or relative.startswith(folder + "/") for folder in SOURCE_FOLDERS):
		return False
	if any(part in relative for part in KEPT_PARTS):
		return True
	return not any(part in relative for part in SKIPPED_PARTS)


def extract_source(archive, destination):
	extracted = 0
	with tarfile.open(archive, mode="r|xz") as tar:
		for member in tar:
			if not member.isfile():
				continue
			relative = member.name.split("/", 1)[1] if "/" in member.name else ""
			if not wanted_source(relative):
				continue
			out = destination / relative
			out.parent.mkdir(parents=True, exist_ok=True)
			out.write_bytes(tar.extractfile(member).read())
			extracted += 1
	if not (destination / "runtimes" / "cmake" / "android" / "Common.cmake").is_file():
		raise RuntimeError(f"runtimes/cmake/android was not found in {archive.name}. Layout changed?")
	return extracted


# generated headers written by CMake with host line endings
def use_line_feeds(folder):
	for path in sorted(Path(folder).rglob("*")):
		if path.is_file():
			data = path.read_bytes()
			if b"\r\n" in data:
				path.write_bytes(data.replace(b"\r\n", b"\n"))


def has_host_path(archive, work):
	data = Path(archive).read_bytes()
	return any(form.encode("utf-8") in data for form in (_forward(work), str(work)))


def _run(command, log):
	with open(log, "ab") as out:
		out.write(("\n$ " + " ".join(str(part) for part in command) + "\n").encode("utf-8"))
		out.flush()
		code = subprocess.run([str(part) for part in command], stdout=out, stderr=subprocess.STDOUT).returncode
	if code != 0:
		raise RuntimeError(f"{Path(str(command[0])).name} failed with exit {code}. See {log}")


def build_abi(prebuilt_dir, versions, abi, source, work, jobs):
	cmake = Path(prebuilt_dir) / "cmake" / "bin" / ("cmake" + EXE)
	install = pack_dir(prebuilt_dir) / abi
	cache = source / "runtimes" / "cmake" / "android" / ABIS[abi][1]
	log = work / f"{abi}.log"
	common = common_options(prebuilt_dir, versions, abi, install, work)

	builtins = work / f"{abi}-builtins"
	_run([cmake, "-S", source / "compiler-rt" / "lib" / "builtins", "-B", builtins, "-C", cache] + common + builtins_options(), log)
	_run([cmake, "--build", builtins, "--parallel", str(jobs)], log)
	_run([cmake, "--install", builtins], log)

	runtimes = work / abi
	_run([cmake, "-S", source / "runtimes", "-B", runtimes, "-C", cache,
		  "-C", source / "libcxx" / "cmake" / "caches" / "AndroidNDK.cmake"] + common + runtimes_options(), log)
	_run([cmake, "--build", runtimes, "--parallel", str(jobs)], log)
	_run([cmake, "--install", runtimes], log)

	for name in ("lib/libc++.a", "lib/libunwind.a", "lib/linux/" + builtins_name(abi), "include/c++/v1/__config_site"):
		if not (install / name).is_file():
			raise RuntimeError(f"{name} is absent from {install} after the build. See {log}")
	use_line_feeds(install / "include")
	for archive in sorted(install.glob("lib/**/*.a")):
		if has_host_path(archive, work):
			raise RuntimeError(f"{archive} has a path of this machine. See {log}")


# builtins + unwinder searched only in clang's resource dir
def install_resource_files(prebuilt_dir, versions, clang):
	resource = subprocess.run([str(clang), "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()
	linux = Path(resource) / "lib" / "linux"
	for abi in versions["abis"]:
		pack = pack_dir(prebuilt_dir) / abi / "lib"
		copies = (
			(pack / "linux" / builtins_name(abi), linux / builtins_name(abi)),
			(pack / "libunwind.a", linux / architecture(abi) / "libunwind.a"),
		)
		for source, target in copies:
			if not target.is_file() or target.read_bytes() != source.read_bytes():
				target.parent.mkdir(parents=True, exist_ok=True)
				shutil.copyfile(source, target)


def default_jobs():
	return max(1, (os.cpu_count() or 2) // 2)


# fetch_archive(url, sha256, name) -> verified local Path
def build(prebuilt_dir, versions, fetch_archive, clang, jobs=None):
	for abi in versions["abis"]:
		architecture(abi)
	pack = pack_dir(prebuilt_dir)
	if is_current(prebuilt_dir, versions):
		print(f"Android target pack {pack_version(versions)} already built. Skipping")
		install_resource_files(prebuilt_dir, versions, clang)
		return
	sysroot = sysroot_dir(prebuilt_dir, versions)
	if not (sysroot / "usr" / "include" / "android" / "api-level.h").is_file():
		raise RuntimeError(f"no Android sysroot at {sysroot}. Run python Scripts/fetch_prebuilt.py --android --accept-android-sdk-license")
	print(f"building the Android target pack {pack_version(versions)} (LLVM {versions['llvm']['version']} runtimes for {', '.join(versions['abis'])})")
	if pack.exists():
		shutil.rmtree(pack)
	work = pack / ".build"
	source = work / "source"
	source.mkdir(parents=True)
	llvm = versions["llvm"]
	archive = fetch_archive(llvm["url"], llvm["sha256"], llvm["url"].rsplit("/", 1)[-1])
	print(f"  unpacking the runtimes' source out of {archive.name} (reads the whole archive)")
	print(f"  {extract_source(archive, source)} file(s) unpacked")
	for abi in versions["abis"]:
		print(f"  building for {triple(abi, versions['minAPI'])}")
		build_abi(prebuilt_dir, versions, abi, source, work, jobs or default_jobs())
	install_resource_files(prebuilt_dir, versions, clang)
	shutil.rmtree(work)
	(pack / ".fetched").write_text(pack_version(versions) + "\n", encoding="utf-8")
	print(f"Android target pack -> {pack}")
