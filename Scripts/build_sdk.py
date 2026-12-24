import argparse
import collections
import fnmatch
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

import toolchain

ROOT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
BUILD_DIR = os.path.join(ROOT_DIR, 'build')
SDK_DIR = os.path.join(ROOT_DIR, 'ShalltearSDK')
PREBUILT_DIR = os.path.join(ROOT_DIR, 'External', 'Prebuilt')
TOOLCHAIN_DIR = os.path.join(SDK_DIR, 'Toolchain')
DIST_DIR = os.path.join(ROOT_DIR, 'Dist')
DOTNET_PIN_PATH = os.path.join(ROOT_DIR, 'Source', 'CSharp', 'DotNetPin.json')



# new license string here will need a Component in generate_notices.py
LLVM_LICENSE = "Apache-2.0 WITH LLVM-exception"
MINGW_HEADERS_LICENSE = "public domain and ZPL-2.1, with LGPL-2.1+ DirectX/DDK headers and GCC's GPLv2+ stdarg.h"
MINGW_RUNTIME_LICENSE = "public domain and ZPL-2.1, plus MIT for winpthreads and winstorecompat"
MONO_CECIL_LICENSE = "MIT"
ROSLYN_LICENSE = "MIT"

SHIP, DROP = True, False

Rule = collections.namedtuple('Rule', 'patterns verdict license why')


def _sysroot_lib_inventory():
	path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'toolchain_sysroot_lib.txt')
	with open(path, 'r', encoding='utf-8') as f:
		return frozenset(
			line.strip() for line in f
			if line.strip() and not line.lstrip().startswith('#')
		)


SYSROOT_LIB_INVENTORY = _sysroot_lib_inventory()

LLVM_BIN_ALLOWLIST = frozenset([
	'x86_64-w64-mingw32-clang++.exe', 'x86_64-w64-mingw32-clang.exe',
	'x86_64-w64-mingw32-c++.exe', 'x86_64-w64-mingw32-g++.exe', 'x86_64-w64-mingw32-gcc.exe',
	'clang.exe', 'clang++.exe', 'clang-23.exe', 'c++.exe', 'cc.exe', 'gcc.exe', 'g++.exe',
	'clang-target-wrapper.exe', 'clang-target-wrapper.sh', 'llvm-wrapper.exe',
	'mingw32-common.cfg', 'x86_64-pc-windows-gnu.cfg', 'x86_64-w64-windows-gnu.cfg',
	'libLLVM-23.dll', 'libclang-cpp.dll',
	'libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll',
	'ld.lld.exe', 'lld-link.exe', 'ld', 'ld-wrapper.sh', 'x86_64-w64-mingw32-ld',
	'llvm-ar.exe', 'llvm-ranlib.exe', 'llvm-lib.exe', 'llvm-dlltool.exe',
	'llvm-nm.exe', 'llvm-objcopy.exe', 'llvm-strip.exe', 'llvm-symbolizer.exe',
	'llvm-rc.exe', 'llvm-windres.exe', 'llvm-cvtres.exe', 'llvm-ml.exe',
	'ar.exe', 'ranlib.exe', 'dlltool.exe', 'nm.exe', 'objcopy.exe', 'strip.exe',
	'windres.exe', 'as.exe',
	'x86_64-w64-mingw32-ar.exe', 'x86_64-w64-mingw32-ranlib.exe',
	'x86_64-w64-mingw32-llvm-ar.exe', 'x86_64-w64-mingw32-llvm-ranlib.exe',
	'x86_64-w64-mingw32-as.exe', 'x86_64-w64-mingw32-dlltool.exe',
	'x86_64-w64-mingw32-nm.exe', 'x86_64-w64-mingw32-objcopy.exe',
	'x86_64-w64-mingw32-strip.exe', 'x86_64-w64-mingw32-windres.exe',
	'clang-scan-deps.exe', 'clang-scan-deps-real.exe', 'clang-scan-deps-wrapper.exe',
	'x86_64-w64-mingw32-clang-scan-deps.exe',
	'clangd.exe',
])

LLVM_LINUX_BIN_ALLOWLIST = frozenset([
	'clang', 'clang++', 'clang-23', 'c++', 'cc', 'gcc', 'g++', 'clang-cpp',
	'clang-target-wrapper', 'clang-target-wrapper.sh', 'llvm-wrapper',
	'lld', 'ld.lld', 'lld-link', 'ld', 'ld-wrapper.sh',
	'llvm-ar', 'llvm-ranlib', 'llvm-lib', 'llvm-dlltool',
	'llvm-nm', 'llvm-objcopy', 'llvm-objdump', 'llvm-readelf', 'llvm-readobj',
	'llvm-strip', 'llvm-symbolizer', 'llvm-rc', 'llvm-windres', 'llvm-cvtres', 'llvm-ml',
	'ar', 'ranlib', 'dlltool', 'nm', 'objcopy', 'objdump', 'readelf', 'strip', 'windres', 'as',
	'clang-scan-deps', 'clang-scan-deps-real', 'clang-scan-deps-wrapper',
	'clangd',
])

LLVM_MACOS_BIN_ALLOWLIST = frozenset([
	'clang', 'clang++', 'clang-23',
	'lld', 'ld.lld', 'ld64.lld',
	'llvm-ar', 'llvm-ranlib', 'llvm-nm',
	'llvm-objcopy', 'llvm-objdump', 'llvm-readelf', 'llvm-readobj',
	'llvm-strip', 'llvm-symbolizer', 'llvm-addr2line',
])

GPL_TOOL_NAMES = frozenset([
	'busybox', 'busybox.exe',
	'mingw32-make', 'mingw32-make.exe',
	'make', 'make.exe',
	'gendef', 'gendef.exe',
	'widl', 'widl.exe',
])

SYSROOT_BIN_ALLOWLIST = frozenset(['libc++.dll', 'libunwind.dll', 'libwinpthread-1.dll'])

MINGW_BIN_RUNTIME = frozenset(['libwinpthread-1.dll'])

LLVM_RULES = (
	Rule(('python/*',), DROP, '',
		 'embedded Python (only lldb reads it, no debugger is staged)'),
	Rule(('busybox/*',), DROP, '',
		 'busybox is GPLv2 + a shell is not part of compiling a module'),
	Rule(('aarch64-w64-mingw32/*', 'armv7-w64-mingw32/*', 'arm64ec-w64-mingw32/*', 'i686-w64-mingw32/*'),
		 DROP, '', 'an architecture this engine doesn\'t target'),
	Rule(('share/*',), DROP, '',
		 'clang-format/clang-doc assets + COPYING files of make, gendef/widl. None staged'),
	Rule(('.fetched',), DROP, '', "fetch_prebuilt.py's version marker"),

	Rule(('x86_64-w64-mingw32/lib/gcrt0.o', 'x86_64-w64-mingw32/lib/gcrt1.o',
		  'x86_64-w64-mingw32/lib/gcrt2.o', 'x86_64-w64-mingw32/lib/libgmon.a'),
		 DROP, '',
		 'GPLv2+: gcrt0.c and profil.c are Red Hat\'s and say "part of Cygwin", which mingw-w64\'s COPYING.MinGW-w64.txt assigns to GPLv2+. Linked only under -pg (which nothing here passes..)'),

	Rule(('include/*.idl',), DROP, '',
		 'an .idl becomes a header only through widl (not staged)'),

	Rule(('LICENSE.TXT',), SHIP, LLVM_LICENSE,
		 "the package's notice (covers every LLVM component below)"),
	Rule(tuple('bin/' + name for name in MINGW_BIN_RUNTIME), SHIP, MINGW_RUNTIME_LICENSE,
		 'winpthreads (imported by clang.exe)'),
	Rule(tuple('bin/' + name for name in LLVM_BIN_ALLOWLIST - MINGW_BIN_RUNTIME), SHIP, LLVM_LICENSE,
		 'drivers/linker/binutils/language server a module compile spawns'),
	Rule(('bin/*',), DROP, '',
		 'every other tool in bin/ (not on the name allowlist)'),

	Rule(('include/c++/*',), SHIP, LLVM_LICENSE,
		 "libc++'s headers (every user translation unit includes them)"),
	Rule(('include/*',), SHIP, MINGW_HEADERS_LICENSE,
		 'the Win32 header set a user module compiles against'),
	Rule(('lib/clang/*/include/*',), SHIP, LLVM_LICENSE,
		 "clang's resource headers (reached before the sysroot's)"),

	Rule(('lib/clang/*/lib/windows/*-aarch64.a', 'lib/clang/*/lib/windows/*-aarch64.dll.a',
		  'lib/clang/*/lib/windows/*-arm.a', 'lib/clang/*/lib/windows/*-arm.dll.a',
		  'lib/clang/*/lib/windows/*-i386.a', 'lib/clang/*/lib/windows/*-i386.dll.a'),
		 DROP, '', "another architecture's compiler-rt"),
	Rule(('lib/clang/*/lib/windows/*',), SHIP, LLVM_LICENSE,
		 'the compiler-rt builtins the linker pulls for 128-bit division and stack probes'),
	Rule(('lib/clang/*/lib/x86_64-unknown-linux-gnu/*',), SHIP, LLVM_LICENSE,
		 'compiler-rt builtins and CRT objects placed here by the Linux target pack'),
	Rule(('lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a', 'lib/clang/*/lib/linux/libclang_rt.builtins-x86_64-android.a',
		  'lib/clang/*/lib/linux/aarch64/libunwind.a', 'lib/clang/*/lib/linux/x86_64/libunwind.a'), SHIP, LLVM_LICENSE,
		 "Android builtins + unwinder placed here by the pack (linked into Android players)"),
	Rule(('lib/*',), DROP, '',
		 "rest of clang's lib/ (runtimes for OSes this engine doesn't target)"),

	Rule(tuple('x86_64-w64-mingw32/lib/' + name for name in SYSROOT_LIB_INVENTORY),
		 SHIP, MINGW_RUNTIME_LICENSE,
		 'CRT objects + Win32 import libs every link (listed in Scripts/toolchain_sysroot_lib.txt)'),
	Rule(tuple('x86_64-w64-mingw32/bin/' + name for name in SYSROOT_BIN_ALLOWLIST),
		 SHIP, MINGW_RUNTIME_LICENSE,
		 "runtime DLLs copied beside a user's game exe"),
	Rule(('x86_64-w64-mingw32/bin/*',), DROP, '',
		 'sysroot\'s other DLLs (OpenMP/AddressSanitizer runtimes, nothing here enables either)'),
	Rule(('x86_64-w64-mingw32/share/*',), SHIP, MINGW_RUNTIME_LICENSE,
		 "COPYING files. generate_notices.py reads them from here + COPYING.MinGW-w64.txt's cross-references resolve inside this directory"),
)

LLVM_LINUX_RULES = (
	Rule(('python/*',), DROP, '',
		 'embedded Python (only lldb reads it, no debugger is staged)'),
	Rule(('busybox/*',), DROP, '',
		 'busybox is GPLv2 + a shell is not part of compiling a module'),
	Rule(('aarch64-w64-mingw32/*', 'armv7-w64-mingw32/*', 'arm64ec-w64-mingw32/*',
		  'generic-w64-mingw32/*', 'i686-w64-mingw32/*', 'x86_64-w64-mingw32/*', 'include/*'),
		 DROP, '', 'Windows/MinGW target sysroot and headers (Linux SDK compiles against Toolchain/linux-x64/sysroot)'),
	Rule(('share/*',), DROP, '',
		 'clang-format/clang-doc assets + COPYING files of make, gendef/widl. None staged'),
	Rule(('.fetched',), DROP, '', "fetch_prebuilt.py's version marker"),
	Rule(('LICENSE.TXT',), SHIP, LLVM_LICENSE,
		 "the package's notice (covers every LLVM component below)"),
	Rule(tuple('bin/' + name for name in LLVM_LINUX_BIN_ALLOWLIST), SHIP, LLVM_LICENSE,
		 'drivers/linker/binutils/language server a Linux module compile spawns'),
	Rule(('bin/*',), DROP, '',
		 'every other tool in bin/ (not on the name allowlist)'),
	Rule(('lib/libLLVM*.so*', 'lib/libclang-cpp.so*', 'lib/libclang.so*',
		  'lib/libRemarks*.so*', 'lib/libc++.so*', 'lib/libc++abi.so*', 'lib/libunwind.so*'),
		 SHIP, LLVM_LICENSE,
		 'LLVM, Clang, and C++ shared libraries imported by the Linux compiler toolchain'),
	Rule(('lib/clang/*/include/*',), SHIP, LLVM_LICENSE,
		 "clang's resource headers"),
	Rule(('lib/clang/*/lib/x86_64-unknown-linux-gnu/*',), SHIP, LLVM_LICENSE,
		 'compiler-rt builtins and CRT objects placed here by the Linux target pack'),
	Rule(('lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a', 'lib/clang/*/lib/linux/libclang_rt.builtins-x86_64-android.a',
		  'lib/clang/*/lib/linux/aarch64/libunwind.a', 'lib/clang/*/lib/linux/x86_64/libunwind.a'), SHIP, LLVM_LICENSE,
		 "Android builtins + unwinder placed here by the pack (linked into Android players)"),
	Rule(('lib/*',), DROP, '',
		 "rest of clang's lib/ (static LLVM archives, CMake files, and foreign OS runtimes)"),
)

LLVM_MACOS_RULES = (
	Rule(('python/*',), DROP, '',
		 'embedded Python (only lldb reads it, no debugger is staged)'),
	Rule(('busybox/*',), DROP, '',
		 'busybox is GPLv2 + a shell is not part of compiling a module'),
	Rule(('aarch64-w64-mingw32/*', 'armv7-w64-mingw32/*', 'arm64ec-w64-mingw32/*',
		  'generic-w64-mingw32/*', 'i686-w64-mingw32/*', 'x86_64-w64-mingw32/*', 'include/*'),
		 DROP, '', 'Windows/MinGW target sysroot and headers (macOS SDK uses Toolchain/LLVM for Android ELF builds only)'),
	Rule(('share/*',), DROP, '',
		 'clang-format/clang-doc assets + COPYING files of make, gendef/widl. None staged'),
	Rule(('.fetched',), DROP, '', "fetch_prebuilt.py's version marker"),
	Rule(('LICENSE.TXT',), SHIP, LLVM_LICENSE,
		 "the package's notice (covers every LLVM component below)"),
	Rule(tuple('bin/' + name for name in LLVM_MACOS_BIN_ALLOWLIST), SHIP, LLVM_LICENSE,
		 'ELF compiler, linker, and binutils for Android builds on macOS'),
	Rule(('bin/*',), DROP, '',
		 'every other tool in bin/ (not on the name allowlist)'),
	Rule(('lib/libLLVM*.dylib', 'lib/libclang-cpp*.dylib'),
		 SHIP, LLVM_LICENSE,
		 'LLVM and Clang shared libraries imported by the macOS Android compiler toolchain'),
	Rule(('lib/clang/*/include/*',), SHIP, LLVM_LICENSE,
		 "clang's resource headers"),
	Rule(('lib/clang/*/lib/linux/libclang_rt.builtins-aarch64-android.a', 'lib/clang/*/lib/linux/libclang_rt.builtins-x86_64-android.a',
		  'lib/clang/*/lib/linux/aarch64/libunwind.a', 'lib/clang/*/lib/linux/x86_64/libunwind.a'), SHIP, LLVM_LICENSE,
		 "Android builtins + unwinder placed here by the pack (linked into Android players)"),
	Rule(('lib/*',), DROP, '',
		 "rest of clang's lib/ (lldb libraries and foreign OS runtimes)"),
)


ENGINE_LICENSE = "MIT"

CSHARP_RULES = (
	Rule(('Shalltear.Runtime.dll', 'Shalltear.Runtime.xml', 'Shalltear.Runtime.runtimeconfig.json'),
		 SHIP, ENGINE_LICENSE, 'C# runtime the editor hosts + script projects reference'),
	Rule(('Shalltear.Physics3D.dll', 'Shalltear.Physics3D.xml', 'Shalltear.Audio.dll', 'Shalltear.Audio.xml', 'Shalltear.Animation.dll',
		  'Shalltear.Animation.xml', 'Shalltear.Network.dll',
		  'Shalltear.Network.xml', 'Shalltear.PostProcessing.dll',
		  'Shalltear.PostProcessing.xml', 'Shalltear.VisualEffects.dll',
		  'Shalltear.VisualEffects.xml', 'Shalltear.ImportPipeline.dll',
		  'Shalltear.ImportPipeline.xml', 'Shalltear.Terrain.dll',
		  'Shalltear.Terrain.xml', 'Shalltear.TerrainPhysics3D.dll',
		  'Shalltear.TerrainPhysics3D.xml', 'Shalltear.TerrainEditor.dll',
		  'Shalltear.TerrainEditor.xml'), SHIP, ENGINE_LICENSE,
		 'C# APIs of packages (referenced by script projects)'),
	Rule(('Shalltear.Editor.dll', 'Shalltear.Editor.xml'), SHIP, ENGINE_LICENSE,
		 'C# API of the editor (referenced by editor-only script assemblies)'),
	Rule(('Shalltear.Generators.dll',), SHIP, ENGINE_LICENSE,
		 'source generator a script compile loads'),
	Rule(('Renamer/Shalltear.Renamer.dll', 'Renamer/Shalltear.Renamer.runtimeconfig.json'), SHIP, ENGINE_LICENSE,
		 "renamer a Release player's script compile runs"),
	Rule(('Renamer/Mono.Cecil*.dll',), SHIP, MONO_CECIL_LICENSE,
		 'assembly reader/writer the renamer loads'),
	Rule(('Refactor/Shalltear.Refactor.dll', 'Refactor/Shalltear.Refactor.runtimeconfig.json'), SHIP, ENGINE_LICENSE,
		 'Roslyn script rename and C++ view header generator tool'),
	Rule(('Refactor/Microsoft.CodeAnalysis.dll', 'Refactor/Microsoft.CodeAnalysis.CSharp.dll'), SHIP, ROSLYN_LICENSE,
		 'Roslyn C# syntax parser and rewriter loaded by Shalltear.Refactor'),
	Rule(('HeaderBinder/Shalltear.HeaderBinder.dll', 'HeaderBinder/Shalltear.HeaderBinder.runtimeconfig.json'), SHIP, ENGINE_LICENSE,
		 'libclang C++ header binding generator for mixed C++/C# projects'),
	Rule(('native/CRTShim.obj', 'native/CRTShimStatic.obj'), SHIP, ENGINE_LICENSE,
		 "startup shims a game's script library or single-file player links"),
	Rule(('native/WebNativeAOTShim.cpp',), SHIP, ENGINE_LICENSE,
		 'WebAssembly NativeAOT-LLVM runtime shim compiled by Web C# player builds'),
	Rule(('native/libs/clang_rt.builtins-x86_64.lib',), SHIP, LLVM_LICENSE,
		 "compiler-rt builtins (the shim's stack probe)"),
	Rule(('native/libs/*.lib',), SHIP, MINGW_RUNTIME_LICENSE,
		 "Win32 import libs a game's script library links"),
	Rule(('Shalltear.Conformance.dll', 'Shalltear.Conformance.Audio.dll', 'Shalltear.Conformance.Editor.dll'), DROP, '',
		 'test assemblies (only the test suite loads them)'),
)

CSHARP_WINDOWS_ONLY = frozenset((
	'native/CRTShim.obj',
	'native/CRTShimStatic.obj',
	'native/libs/clang_rt.builtins-x86_64.lib',
))

LIBCLANG_RULES = (
	Rule(('LICENSE.TXT',), SHIP, LLVM_LICENSE,
		 "libclang's LLVM license notice"),
	Rule(('bin/libclang.dll',), SHIP, LLVM_LICENSE,
		 'libclang shared library loaded by Shalltear.HeaderBinder on Windows'),
	Rule(('lib/libclang.so*', 'lib/libLLVM*.so*', 'lib/libRemarks*.so*',
		  'lib/libc++.so*', 'lib/libc++abi.so*', 'lib/libunwind.so*'), SHIP, LLVM_LICENSE,
		 'libclang shared library and runtime dependencies loaded by Shalltear.HeaderBinder on Linux'),
	Rule(('lib/libclang.dylib',), SHIP, LLVM_LICENSE,
		 'libclang shared library loaded by Shalltear.HeaderBinder on macOS'),
	Rule(('lib/libclang-cpp*.dylib',), DROP, '',
		 'clang-format shared library (not loaded by Shalltear.HeaderBinder)'),
	Rule(('bin/clang-format',), DROP, '',
		 'developer formatting tool (not shipped in the SDK)'),
	Rule(('python/*',), DROP, '',
		 'developer Python bindings (not needed at SDK runtime)'),
	Rule(('.fetched',), DROP, '',
		 "fetch_prebuilt.py's version marker"),
)


ENGINE_RUNTIME_LICENSE = "MIT, with third-party code compiled in (listed in THIRD-PARTY-NOTICES-Android.txt)"
ENGINE_WEB_RUNTIME_LICENSE = "MIT, with third-party code compiled in (listed in THIRD-PARTY-NOTICES-Web.txt)"
ENGINE_APPLE_RUNTIME_LICENSE = "MIT, with third-party code compiled in (listed in THIRD-PARTY-NOTICES-Runtime.txt)"

ANDROID_PACK_RULES = (
	Rule(('include/c++/v1/*',), SHIP, LLVM_LICENSE,
		 "libc++'s headers + the ABI's __config_site (used by Android player compiles)"),
	Rule(('include/__libunwind_config.h', 'include/libunwind.h', 'include/libunwind.modulemap', 'include/unwind.h',
		  'include/unwind_arm_ehabi.h', 'include/unwind_itanium.h', 'include/mach-o/compact_unwind_encoding.h'), SHIP, LLVM_LICENSE,
		 "libunwind's headers"),
	Rule(('lib/libc++.a', 'lib/libc++abi.a', 'lib/libunwind.a'), SHIP, LLVM_LICENSE,
		 'C++ runtime linked statically into Android players (libc++abi + the unwinder merged into libc++.a)'),
	Rule(('lib/libc++experimental.a',), DROP, '', 'linked only with -fexperimental-library (passed by no player build)'),
	Rule(('lib/libc++.modules.json', 'share/*'), DROP, '', "std module's sources (no C++ modules built here)"),
	Rule(('lib/linux/*',), DROP, '', "pack's copy of the builtins (the resource directory's copy is linked)"),
)

ANDROID_SDK_RULES = (
	Rule(('Lib/cmake/Shalltear/*',), SHIP, ENGINE_LICENSE, "package's CMake files (found by player builds)"),
	Rule(('Lib/*.a',), SHIP, ENGINE_RUNTIME_LICENSE, "engine/package archives (linked into Android players)"),
	Rule(('Include/*',), SHIP, ENGINE_LICENSE, "the engine's public headers"),
	Rule(('PlayerSource/*',), SHIP, ENGINE_LICENSE, 'entry sources (compiled by each player build)'),
	Rule(('Packages/*/package.json',), SHIP, ENGINE_LICENSE, "each package's manifest"),
	Rule(('bin/Android/*.dex', 'bin/Android/*.jar'), SHIP, ENGINE_LICENSE,
		 "engine's Java classes (the player's activity + the packages' bridges)"),
	Rule(('LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'THIRD-PARTY-NOTICES-Runtime.txt', 'THIRD-PARTY-NOTICES-Android.txt', 'THIRD-PARTY-NOTICES-Web.txt'),
		 SHIP, ENGINE_LICENSE, 'notices (THIRD-PARTY-NOTICES-Android.txt copied into Android games)'),
	Rule(('EngineAssets/*',), DROP, '', "copy of the editor's EngineAssets (builds read the editor's)"),
)

WEB_SDK_RULES = (
	Rule(('Lib/cmake/Shalltear/*',), SHIP, ENGINE_LICENSE, "package's CMake files (found by player builds, Web.cmake and WebRules.cmake among them)"),
	Rule(('Lib/*.a',), SHIP, ENGINE_WEB_RUNTIME_LICENSE, "engine/package archives (linked into web players)"),
	Rule(('Include/*',), SHIP, ENGINE_LICENSE, "the engine's public headers"),
	Rule(('PlayerSource/*',), SHIP, ENGINE_LICENSE, 'entry sources (compiled by each player build)'),
	Rule(('Packages/*/package.json',), SHIP, ENGINE_LICENSE, "each package's manifest"),
	Rule(('bin/Web/ShalltearHost.js', 'bin/Web/ShalltearPage.js', 'bin/Web/WebAudioHost.js', 'bin/Web/WebCSharpHost.js',
		  'bin/Web/WebNetworkHost.js'), SHIP, ENGINE_LICENSE,
		 "host/package scripts (linked into each web module using them)"),
	Rule(('LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'THIRD-PARTY-NOTICES-Runtime.txt', 'THIRD-PARTY-NOTICES-Android.txt', 'THIRD-PARTY-NOTICES-Web.txt'),
		 SHIP, ENGINE_LICENSE, 'notices (THIRD-PARTY-NOTICES-Web.txt copied into web games)'),
	Rule(('EngineAssets/*',), DROP, '', "copy of the editor's EngineAssets (builds read the editor's, the page templates among them)"),
)

IOS_SDK_RULES = (
	Rule(('Lib/cmake/Shalltear/*',), SHIP, ENGINE_LICENSE, "package's CMake files (found by iOS player builds, IOS.cmake among them)"),
	Rule(('Lib/*.a',), SHIP, ENGINE_APPLE_RUNTIME_LICENSE, "engine/package/mbedTLS archives (linked statically into iOS players)"),
	Rule(('Include/*',), SHIP, ENGINE_LICENSE, "the engine's public headers"),
	Rule(('PlayerSource/*',), SHIP, ENGINE_LICENSE, 'entry sources (compiled by each iOS player build)'),
	Rule(('Packages/*/package.json',), SHIP, ENGINE_LICENSE, "each package's manifest"),
	Rule(('LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'THIRD-PARTY-NOTICES-Runtime.txt', 'THIRD-PARTY-NOTICES-Android.txt', 'THIRD-PARTY-NOTICES-Web.txt'),
		 SHIP, ENGINE_LICENSE, 'notices (THIRD-PARTY-NOTICES-Runtime.txt copied into iOS app bundles)'),
	Rule(('EngineAssets/*',), DROP, '', "copy of the editor's EngineAssets (builds read the editor's)"),
)

ANDROID_ABIS = ('arm64-v8a', 'x86_64')
IOS_PLATFORMS = (('iphoneos-arm64', 'OS'), ('iphonesimulator-arm64', 'SIMULATOR'))
IOS_SDK_DIR = os.path.join(SDK_DIR, 'iOS')
IOS_REQUIRED = ('Lib/ShalltearCore.a', 'Lib/CSharp.a', 'Lib/cmake/Shalltear/ShalltearConfig.cmake',
				'Lib/cmake/Shalltear/Toolchains/IOS.cmake', 'PlayerSource/Platform/iOS/iOSEntry.mm',
				'THIRD-PARTY-NOTICES-Runtime.txt')
ANDROID_TOOLS_DIR = os.path.join(PREBUILT_DIR, 'android')
ANDROID_SDK_DIR = os.path.join(SDK_DIR, 'Android')
ANDROID_PACK_DIR = os.path.join(TOOLCHAIN_DIR, 'Android', 'pack')
# fetched on the user's machine under Google's license, never packaged
FETCHED_FOLDERS = frozenset(('ndk', 'build-tools', 'platforms', 'platform-tools', 'jdk'))
WEB_TOOLS_DIR = os.path.join(PREBUILT_DIR, 'web')
WEB_SDK_DIR = os.path.join(SDK_DIR, 'Web')
# downloaded by the editor on a user's machine, never packaged
WEB_TOOL_FOLDERS = frozenset(('emscripten', 'emdawnwebgpu', 'node', 'python', 'tint', 'chrome'))
WEB_REQUIRED = ('Lib/ShalltearCore.a', 'Lib/CSharp.a', 'Lib/cmake/Shalltear/Toolchains/Web.cmake', 'Lib/cmake/Shalltear/Toolchains/WebRules.cmake',
				'Lib/cmake/Shalltear/Toolchains/WebVersions.json', 'bin/Web/ShalltearHost.js', 'bin/Web/ShalltearPage.js',
				'bin/Web/WebAudioHost.js', 'bin/Web/WebCSharpHost.js', 'bin/Web/WebNetworkHost.js', 'THIRD-PARTY-NOTICES-Web.txt')


def classify(relative, rules=LLVM_RULES):
	for rule in rules:
		for pattern in rule.patterns:
			if fnmatch.fnmatchcase(relative, pattern):
				return rule
	return None

def run_cmd(cmd, cwd):
	print(f"Running: {' '.join(cmd)}")
	result = subprocess.run(cmd, cwd=cwd, text=True)
	if result.returncode != 0:
		print(f"Error: Command failed with code {result.returncode}")
		sys.exit(1)

JOBS = None


def build_command():
	return ["cmake", "--build", ".", "--config", "Release", "--parallel"] + ([str(JOBS)] if JOBS else [])


def launcher_cmake_args(include_objcxx=False):
	launcher = os.environ.get('SHALLTEAR_COMPILER_LAUNCHER', '').strip()
	if not launcher:
		return []
	args = [
		f"-DCMAKE_C_COMPILER_LAUNCHER={launcher}",
		f"-DCMAKE_CXX_COMPILER_LAUNCHER={launcher}",
	]
	if include_objcxx:
		args.append(f"-DCMAKE_OBJCXX_COMPILER_LAUNCHER={launcher}")
	return args


def sdk_content_root(platform='windows'):
	if platform == 'macos':
		return os.path.join(SDK_DIR, 'Shalltear.app', 'Contents', 'Resources')
	return SDK_DIR


def toolchain_root(platform='windows'):
	if platform == 'macos':
		return os.path.join(sdk_content_root(platform), 'Toolchain')
	return TOOLCHAIN_DIR


def android_sdk_root(platform='windows'):
	if platform == 'macos':
		return os.path.join(sdk_content_root(platform), 'Android')
	return ANDROID_SDK_DIR


def android_pack_root(platform='windows'):
	if platform == 'macos':
		return os.path.join(toolchain_root(platform), 'Android', 'pack')
	return ANDROID_PACK_DIR


def ios_sdk_root(platform='windows'):
	if platform == 'macos':
		return os.path.join(sdk_content_root(platform), 'iOS')
	return IOS_SDK_DIR


def web_sdk_root(platform='windows'):
	if platform == 'macos':
		return os.path.join(sdk_content_root(platform), 'Web')
	return WEB_SDK_DIR


def install_prefix(is_shared, platform='windows'):
	return SDK_DIR if is_shared else os.path.join(sdk_content_root(platform), 'Static')

def build_engine(is_shared, platform='windows', clean_intermediates=False):
	mode_str = "SHARED" if is_shared else "STATIC"
	build_path = os.path.join(BUILD_DIR, mode_str)
	os.makedirs(build_path, exist_ok=True)

	cmake_cmd = [
		"cmake", ROOT_DIR,
		"-G", "Ninja",
		f"-DSHALLTEAR_BUILD_SHARED={'ON' if is_shared else 'OFF'}",
		"-DSHALLTEAR_BUILD_TESTS=OFF",
		"-DSHALLTEAR_BUILD_BENCHMARKS=OFF",
		"-DSHALLTEAR_CSHARP=ON",
		"-DCMAKE_BUILD_TYPE=Release"
	]
	if platform == 'linux':
		cmake_cmd.append(f"-DCMAKE_TOOLCHAIN_FILE={os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'Linux-x64.cmake')}")
	elif platform == 'macos':
		cmake_cmd.append(f"-DCMAKE_TOOLCHAIN_FILE={os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'MacOS-arm64.cmake')}")
	else:
		cmake_cmd += [
			f"-DCMAKE_CXX_COMPILER={toolchain.CXX_COMPILER}",
			f"-DCMAKE_C_COMPILER={toolchain.C_COMPILER}",
		]
	cmake_cmd += launcher_cmake_args(include_objcxx=(platform == 'macos'))
	run_cmd(cmake_cmd, cwd=build_path)

	run_cmd(build_command(), cwd=build_path)

	install_cmd = ["cmake", "--install", ".", "--config", "Release",
				   "--prefix", install_prefix(is_shared, platform)]
	run_cmd(install_cmd, cwd=build_path)
	if clean_intermediates:
		shutil.rmtree(build_path, ignore_errors=True)
	return build_path


def android_missing(platform='windows'):
	with open(os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'AndroidVersions.json'), encoding='utf-8') as f:
		versions = json.load(f)
	needed = [os.path.join(ANDROID_TOOLS_DIR, 'ndk', versions['ndk']['version']),
			  os.path.join(ANDROID_TOOLS_DIR, 'jdk', versions['jdk']['version']),
			  os.path.join(ANDROID_TOOLS_DIR, 'build-tools', versions['buildTools']['version']),
			  os.path.join(ANDROID_TOOLS_DIR, 'platforms', f"android-{versions['platform']['api']}")]
	needed += [os.path.join(ANDROID_TOOLS_DIR, 'pack', abi) for abi in ANDROID_ABIS]
	if platform == 'macos':
		needed.append(os.path.join(PREBUILT_DIR, 'llvm-mingw', 'bin'))
	return [path for path in needed if not os.path.isdir(path)]


def build_android(abi, platform='windows', clean_intermediates=False):
	build_path = os.path.join(BUILD_DIR, f"ANDROID-{abi}")
	os.makedirs(build_path, exist_ok=True)
	run_cmd(["cmake", ROOT_DIR, "-G", "Ninja",
			 f"-DCMAKE_TOOLCHAIN_FILE={os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'Android.cmake')}",
			 f"-DSHALLTEAR_ANDROID_ABI={abi}",
			 "-DSHALLTEAR_BUILD_SHARED=OFF",
			 "-DSHALLTEAR_BUILD_TESTS=OFF",
			 "-DSHALLTEAR_BUILD_BENCHMARKS=OFF",
			 "-DCMAKE_BUILD_TYPE=Release"] + launcher_cmake_args(), cwd=build_path)
	run_cmd(build_command(), cwd=build_path)
	run_cmd(["cmake", "--install", ".", "--config", "Release", "--prefix", os.path.join(android_sdk_root(platform), abi)], cwd=build_path)
	if clean_intermediates:
		shutil.rmtree(build_path, ignore_errors=True)


def web_missing():
	with open(os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'WebVersions.json'), encoding='utf-8') as f:
		versions = json.load(f)
	needed = [os.path.join(WEB_TOOLS_DIR, 'emscripten', versions['emscripten']['version'], 'emscripten', '.emscripten'),
			  os.path.join(WEB_TOOLS_DIR, 'node', versions['node']['version']),
			  os.path.join(WEB_TOOLS_DIR, 'emdawnwebgpu', versions['dawn']['tag'], 'emdawnwebgpu.port.py')]
	if os.name == 'nt':
		needed.append(os.path.join(WEB_TOOLS_DIR, 'python', versions['python']['version'], 'python.exe'))
	elif sys.platform == 'darwin':
		needed.append(os.path.join(WEB_TOOLS_DIR, 'python', versions['python']['version'], 'bin', 'python3'))
	return [path for path in needed if not os.path.exists(path)]


def build_web(platform='windows', clean_intermediates=False):
	build_path = os.path.join(BUILD_DIR, 'WEB')
	os.makedirs(build_path, exist_ok=True)
	run_cmd(["cmake", ROOT_DIR, "-G", "Ninja",
			 f"-DCMAKE_TOOLCHAIN_FILE={os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'Web.cmake')}",
			 "-DSHALLTEAR_BUILD_TESTS=OFF",
			 "-DSHALLTEAR_BUILD_BENCHMARKS=OFF",
			 "-DSHALLTEAR_CSHARP=ON",
			 "-DCMAKE_BUILD_TYPE=Release"], cwd=build_path)
	run_cmd(build_command(), cwd=build_path)
	run_cmd(["cmake", "--install", ".", "--config", "Release", "--prefix", web_sdk_root(platform)], cwd=build_path)
	if clean_intermediates:
		shutil.rmtree(build_path, ignore_errors=True)


def build_ios(folder, ios_platform, clean_intermediates=False):
	build_path = os.path.join(BUILD_DIR, f"IOS-{folder}")
	os.makedirs(build_path, exist_ok=True)
	run_cmd(["cmake", ROOT_DIR, "-G", "Ninja",
			 f"-DCMAKE_TOOLCHAIN_FILE={os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'IOS.cmake')}",
			 f"-DSHALLTEAR_IOS_PLATFORM={ios_platform}",
			 "-DSHALLTEAR_BUILD_SHARED=OFF",
			 "-DSHALLTEAR_BUILD_TESTS=OFF",
			 "-DSHALLTEAR_BUILD_BENCHMARKS=OFF",
			 "-DSHALLTEAR_CSHARP=ON",
			 "-DCMAKE_BUILD_TYPE=Release"] + launcher_cmake_args(include_objcxx=True), cwd=build_path)
	run_cmd(build_command(), cwd=build_path)
	run_cmd(["cmake", "--install", ".", "--config", "Release", "--prefix", os.path.join(ios_sdk_root('macos'), folder)], cwd=build_path)
	if clean_intermediates:
		shutil.rmtree(build_path, ignore_errors=True)


def classify_staged(directory, rules, label):
	unclassified = []
	shipped = 0
	for root, _, files in os.walk(directory):
		for file_name in files:
			absolute = os.path.join(root, file_name)
			relative = os.path.relpath(absolute, directory).replace(os.sep, '/')
			rule = classify(relative, rules)
			if rule is None:
				unclassified.append(relative)
			elif rule.verdict is DROP:
				os.remove(absolute)
			else:
				shipped += 1
	if unclassified:
		print(f"Error: {len(unclassified)} file(s) under {label} match no rule.")
		print("  Read each one, decide whether it may ship and under what license, then add a rule.")
		for relative in sorted(unclassified)[:40]:
			print(f"    {relative}")
		sys.exit(1)
	for root, folders, _ in os.walk(directory, topdown=False):
		for folder in folders:
			path = os.path.join(root, folder)
			if not os.listdir(path):
				os.rmdir(path)
	return shipped


def stage_android(platform='windows'):
	sdk_dir = android_sdk_root(platform)
	pack_root = android_pack_root(platform)
	for abi in ANDROID_ABIS:
		shipped = classify_staged(os.path.join(sdk_dir, abi), ANDROID_SDK_RULES, f"Android/{abi}")
		if not os.path.isfile(os.path.join(sdk_dir, abi, 'bin', 'Android', 'classes.dex')):
			print(f"Error: Android/{abi} has no bin/Android/classes.dex")
			sys.exit(1)
		pack = os.path.join(pack_root, abi)
		copy_tree(os.path.join(ANDROID_TOOLS_DIR, 'pack', abi), pack)
		packed = classify_staged(pack, ANDROID_PACK_RULES, f"the pack ({abi})")
		print(f"  Android {abi:<9} {shipped:>5} file(s), pack {packed:>5} file(s)")


def stage_web(directory):
	shipped = classify_staged(directory, WEB_SDK_RULES, "Web")
	missing = [relative for relative in WEB_REQUIRED if not os.path.isfile(os.path.join(directory, relative.replace('/', os.sep)))]
	if missing:
		print(f"Error: Web lacks {', '.join(missing)}")
		sys.exit(1)
	print(f"  Web               {shipped:>5} file(s)")


def stage_ios(directory, label="iOS"):
	shipped = classify_staged(directory, IOS_SDK_RULES, label)
	missing = [relative for relative in IOS_REQUIRED if not os.path.isfile(os.path.join(directory, relative.replace('/', os.sep)))]
	if missing:
		print(f"Error: {label} lacks {', '.join(missing)}")
		sys.exit(1)
	print(f"  {label:<18} {shipped:>5} file(s)")


def fetched_paths(directory, folders=FETCHED_FOLDERS):
	found = []
	for root, _, files in os.walk(directory):
		for file_name in files:
			relative = os.path.relpath(os.path.join(root, file_name), directory).replace(os.sep, '/')
			if folders.intersection(relative.split('/')[:-1]):
				found.append(relative)
	return sorted(found)


def verify_nothing_fetched():
	found = fetched_paths(SDK_DIR)
	if found:
		print("Error: the package has files of a fetched folder (NDK/SDK/JDK files must never ship):")
		for relative in found[:20]:
			print(f"    {relative}")
		sys.exit(1)
	tools = fetched_paths(SDK_DIR, WEB_TOOL_FOLDERS)
	if tools:
		print("Error: the package has files of the Web tools (downloaded by the editor, must never ship):")
		for relative in tools[:20]:
			print(f"    {relative}")
		sys.exit(1)


def build_linux_static(clean_intermediates=False):
	build_path = os.path.join(BUILD_DIR, 'STATIC-LINUX')
	os.makedirs(build_path, exist_ok=True)
	toolchain_file = os.path.join(ROOT_DIR, 'CMake', 'Toolchains', 'Linux-x64.cmake')
	cmake_cmd = [
		"cmake", ROOT_DIR,
		"-G", "Ninja",
		f"-DCMAKE_TOOLCHAIN_FILE={toolchain_file}",
		"-DSHALLTEAR_BUILD_SHARED=OFF",
		"-DSHALLTEAR_BUILD_TESTS=OFF",
		"-DSHALLTEAR_BUILD_BENCHMARKS=OFF",
		"-DSHALLTEAR_CSHARP=ON",
		"-DCMAKE_BUILD_TYPE=Release",
	] + launcher_cmake_args()
	run_cmd(cmake_cmd, cwd=build_path)
	run_cmd(build_command(), cwd=build_path)
	install_cmd = [
		"cmake", "--install", ".", "--config", "Release",
		"--prefix", os.path.join(SDK_DIR, 'Static', 'linux-x86_64'),
	]
	run_cmd(install_cmd, cwd=build_path)
	if clean_intermediates:
		shutil.rmtree(build_path, ignore_errors=True)
	return build_path


def artifact_dirt(porcelain):
	dirt = []
	for line in porcelain.splitlines():
		if not line.strip():
			continue
		if line.startswith("?? "):
			path = line[3:].strip('"')
			if path.startswith(".") or "/" not in path:
				continue
		dirt.append(line)
	return dirt


def working_tree_dirt():
	result = subprocess.run(["git", "status", "--porcelain"], cwd=ROOT_DIR,
							capture_output=True, text=True)
	if result.returncode != 0:
		return ["(not a git checkout, no commit to provide)"]
	return artifact_dirt(result.stdout) or None


def packaged_commit(platform='windows'):
	config = os.path.join(sdk_content_root(platform), 'Lib', 'cmake', 'Shalltear', 'ShalltearConfig.cmake')
	with open(config, 'r', encoding='utf-8') as f:
		match = re.search(r'set\(SHALLTEAR_GIT_COMMIT "([^"]*)"\)', f.read())
	return match.group(1) if match else ""


ARCHIVE_NAME = re.compile(r'^Shalltear-dev-[0-9a-f]{12}-windows-x64\.zip$')
LINUX_ARCHIVE_NAME = re.compile(r'^Shalltear-dev-[0-9a-f]{12}-linux-x64\.tar\.gz$')
MACOS_ARCHIVE_NAME = re.compile(r'^Shalltear-dev-[0-9a-f]{12}-macos-arm64\.tar\.gz$')


def superseded_archives(names, keeping, pattern=ARCHIVE_NAME):
	return sorted(name for name in names
				  if name != keeping and pattern.match(name))


def archive_sdk(platform='windows'):
	dirt = working_tree_dirt()
	if dirt:
		print("NO ARCHIVE WRITTEN: the working tree isn't clean (archive can't provide a commit).")
		print("The SDK above is complete and usable.")
		for line in dirt[:10]:
			print(f"    {line}")
		if len(dirt) > 10:
			print(f"    ... and {len(dirt) - 10} more")
		return

	commit = packaged_commit(platform)
	if not commit:
		print("NO ARCHIVE WRITTEN: the packaged ShalltearConfig.cmake has no commit.")
		return

	os.makedirs(DIST_DIR, exist_ok=True)
	if platform == 'linux':
		stem = f"Shalltear-dev-{commit}-linux-x64"
		archive_name = stem + ".tar.gz"
		pattern = LINUX_ARCHIVE_NAME
	elif platform == 'macos':
		stem = f"Shalltear-dev-{commit}-macos-arm64"
		archive_name = stem + ".tar.gz"
		pattern = MACOS_ARCHIVE_NAME
	else:
		stem = f"Shalltear-dev-{commit}-windows-x64"
		archive_name = stem + ".zip"
		pattern = ARCHIVE_NAME

	archive_path = os.path.join(DIST_DIR, archive_name)
	for path in (archive_path, archive_path + ".sha256"):
		if os.path.exists(path):
			os.remove(path)
	for name in superseded_archives(os.listdir(DIST_DIR), archive_name, pattern):
		for stale in (os.path.join(DIST_DIR, name), os.path.join(DIST_DIR, name + ".sha256")):
			if os.path.exists(stale):
				os.remove(stale)
		print(f"Removed superseded {name}. Rebuild it from its commit if you need it back")

	print(f"Archiving {SDK_DIR} -> {archive_path}")
	raw = 0
	for directory, _, files in os.walk(SDK_DIR):
		for file_name in files:
			full = os.path.join(directory, file_name)
			if not os.path.islink(full):
				raw += os.path.getsize(full)

	if platform in ('linux', 'macos'):
		with tempfile.TemporaryDirectory(dir=ROOT_DIR, prefix='.stage-tar-') as stage_parent:
			staged_named = os.path.join(stage_parent, stem)
			os.rename(SDK_DIR, staged_named)
			try:
				run_cmd(["tar", "-C", stage_parent, "-czf", archive_path, stem], cwd=ROOT_DIR)
			finally:
				os.rename(staged_named, SDK_DIR)
	else:
		with zipfile.ZipFile(archive_path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
			for directory, _, files in os.walk(SDK_DIR):
				for file_name in sorted(files):
					absolute = os.path.join(directory, file_name)
					relative = os.path.relpath(absolute, SDK_DIR).replace(os.sep, '/')
					archive.write(absolute, f"{stem}/{relative}")

	digest = hashlib.sha256()
	with open(archive_path, 'rb') as f:
		for block in iter(lambda: f.read(1 << 20), b""):
			digest.update(block)
	size = os.path.getsize(archive_path)
	sha256_hex = digest.hexdigest()
	with open(archive_path + ".sha256", 'w', encoding='utf-8', newline='\n') as f:
		f.write(f"{sha256_hex}  {os.path.basename(archive_path)}\n")

	print("\n======== Ready to upload ========")
	print(f"  file      {archive_path}")
	print(f"  bytes     {size:,}")
	print(f"  sha256    {sha256_hex}")
	print(f"  contents  {raw:,} B unpacked, under a single {stem}/ directory")
	if platform == 'windows':
		with zipfile.ZipFile(archive_path) as written:
			parts = archive_parts((info.filename.split('/', 1)[1], info.compress_size) for info in written.infolist())
		for part, compressed in parts:
			print(f"  part      {part:<24} {compressed:>13,} B")


def archive_parts(entries):
	totals = collections.Counter()
	for relative, compressed in entries:
		pieces = relative.split('/')
		depth = 2 if pieces[0] in ('Android', 'iOS', 'Toolchain') and len(pieces) > 2 else 1
		totals['/'.join(pieces[:depth]) if len(pieces) > depth else '(top level)'] += compressed
	return sorted(totals.items(), key=lambda item: -item[1])


def llvm_wanted(relative, unclassified=None, rules=LLVM_RULES):
	rule = classify(relative, rules)
	if rule is None:
		if unclassified is not None:
			unclassified.append(relative)
		return False
	return rule.verdict


def libclang_wanted(relative, unclassified=None):
	rule = classify(relative, LIBCLANG_RULES)
	if rule is None:
		if unclassified is not None:
			unclassified.append(relative)
		return False
	return rule.verdict


def copy_tree(source, destination, wanted=None, preserve_symlinks=False):
	copied = 0
	for directory, dirnames, files in os.walk(source):
		entries = list(files)
		if preserve_symlinks:
			dir_links = [d for d in dirnames if os.path.islink(os.path.join(directory, d))]
			entries += dir_links
			for d in dir_links:
				dirnames.remove(d)
		for file_name in sorted(entries):
			absolute = os.path.join(directory, file_name)
			relative = os.path.relpath(absolute, source).replace(os.sep, '/')
			if wanted and not wanted(relative):
				continue
			target = os.path.join(destination, relative.replace('/', os.sep))
			os.makedirs(os.path.dirname(target), exist_ok=True)
			if preserve_symlinks and os.path.islink(absolute):
				if os.path.lexists(target):
					os.unlink(target)
				os.symlink(os.readlink(absolute), target)
			else:
				shutil.copy2(absolute, target)
			copied += 1
	return copied


def verify_toolchain(bundle_dotnet=False, bundle_linux=False, bundle_android=False, platform='windows'):
	tc_dir = toolchain_root(platform)
	llvm_root = os.path.join(tc_dir, 'LLVM')
	libclang_root = os.path.join(tc_dir, 'libclang')
	cmake_share_root = os.path.join(tc_dir, 'CMake', 'share') + os.sep
	optional_roots = tuple(
		os.path.join(tc_dir, name) + os.sep
		for name in ('DotNet', 'NuGet', 'linux-x64')
	)
	llvm_rules = LLVM_LINUX_RULES if platform == 'linux' else (LLVM_MACOS_RULES if platform == 'macos' else LLVM_RULES)
	if platform == 'linux':
		allowed = LLVM_LINUX_BIN_ALLOWLIST | {'cmake', 'ctest', 'cpack', 'ninja'}
	elif platform == 'macos':
		allowed = (LLVM_MACOS_BIN_ALLOWLIST if bundle_android else set()) | {'cmake', 'ctest', 'cpack', 'ccmake', 'ninja', 'libclang.dylib'}
	else:
		allowed = LLVM_BIN_ALLOWLIST | {'cmake.exe', 'ninja.exe', 'libclang.dll'}
	offenders = []
	executables = 0
	staged = 0
	for directory, dirnames, files in os.walk(tc_dir):
		if platform in ('linux', 'macos'):
			for name in dirnames:
				full_dir = os.path.join(directory, name)
				if os.path.islink(full_dir) and not os.path.exists(full_dir):
					offenders.append(f"  broken directory symlink: {full_dir} -> {os.readlink(full_dir)}")
		for file_name in files:
			absolute = os.path.join(directory, file_name)
			staged += 1
			if file_name in GPL_TOOL_NAMES:
				offenders.append(f"  GPL tool: {absolute}")
				continue
			if platform in ('linux', 'macos') and os.path.islink(absolute) and not os.path.exists(absolute):
				offenders.append(f"  broken symlink: {absolute} -> {os.readlink(absolute)}")
				continue
			if absolute.startswith(llvm_root + os.sep):
				relative = os.path.relpath(absolute, llvm_root).replace(os.sep, '/')
				rule = classify(relative, llvm_rules)
				if rule is None:
					offenders.append(f"  staged but no rule classifies it: {relative}")
				elif rule.verdict is DROP:
					offenders.append(f"  staged although a rule drops it ({rule.why}): {relative}")
			elif absolute.startswith(libclang_root + os.sep):
				relative = os.path.relpath(absolute, libclang_root).replace(os.sep, '/')
				rule = classify(relative, LIBCLANG_RULES)
				if rule is None:
					offenders.append(f"  staged in libclang/ but no rule classifies it: {relative}")
				elif rule.verdict is DROP:
					offenders.append(f"  staged in libclang/ although a rule drops it ({rule.why}): {relative}")
			if absolute.startswith(optional_roots):
				continue
			if platform in ('linux', 'macos'):
				is_exec = (not os.path.islink(absolute)) and os.access(absolute, os.X_OK)
				if not is_exec:
					continue
				if absolute.startswith(cmake_share_root):
					continue
				executables += 1
				if (file_name not in allowed
						and not absolute.startswith(llvm_root + os.sep)
						and not absolute.startswith(libclang_root + os.sep)):
					offenders.append(f"  executable not on the allowlist: {absolute}")
			else:
				if not file_name.lower().endswith(('.exe', '.dll')):
					continue
				executables += 1
				if file_name not in allowed and not absolute.startswith(llvm_root + os.sep):
					offenders.append(f"  not on the allowlist: {absolute}")
	if platform == 'linux':
		required_execs = [
			os.path.join(SDK_DIR, 'Shalltear'),
			os.path.join(TOOLCHAIN_DIR, 'LLVM', 'bin', 'clang++'),
			os.path.join(TOOLCHAIN_DIR, 'LLVM', 'bin', 'ld.lld'),
			os.path.join(TOOLCHAIN_DIR, 'CMake', 'bin', 'cmake'),
			os.path.join(TOOLCHAIN_DIR, 'Ninja', 'ninja'),
		]
		for exe in required_execs:
			if not (os.path.isfile(exe) and os.access(exe, os.X_OK)):
				offenders.append(f"  missing or not +x: {exe}")
		required = [
			os.path.join(TOOLCHAIN_DIR, 'LLVM', 'LICENSE.TXT'),
			os.path.join(TOOLCHAIN_DIR, 'libclang', 'lib', 'libclang.so'),
			os.path.join(TOOLCHAIN_DIR, 'libclang', 'LICENSE.TXT'),
			os.path.join(TOOLCHAIN_DIR, 'linux-x64', 'sysroot', 'usr', 'include',
						 'x86_64-unknown-linux-gnu', 'c++', 'v1', '__config_site'),
			os.path.join(TOOLCHAIN_DIR, 'linux-x64', 'sysroot', 'usr', 'lib', 'x86_64-linux-gnu', 'Scrt1.o'),
			os.path.join(TOOLCHAIN_DIR, 'linux-x64', 'sysroot', 'usr', 'lib', 'x86_64-linux-gnu', 'libc_nonshared.a'),
			os.path.join(TOOLCHAIN_DIR, 'linux-x64', 'sysroot', 'lib', 'x86_64-linux-gnu', 'libgcc_s.so.1'),
			os.path.join(SDK_DIR, 'ShalltearCore.so'),
			os.path.join(SDK_DIR, 'libdxcompiler.so'),
			os.path.join(SDK_DIR, 'libc++.so.1'),
			os.path.join(SDK_DIR, 'libc++abi.so.1'),
		]
	elif platform == 'macos':
		app_contents = os.path.join(SDK_DIR, 'Shalltear.app', 'Contents')
		required_execs = [
			os.path.join(app_contents, 'MacOS', 'Shalltear'),
			os.path.join(tc_dir, 'CMake', 'bin', 'cmake'),
			os.path.join(tc_dir, 'Ninja', 'ninja'),
		]
		if bundle_android:
			required_execs += [
				os.path.join(tc_dir, 'LLVM', 'bin', 'clang++'),
				os.path.join(tc_dir, 'LLVM', 'bin', 'ld.lld'),
				os.path.join(tc_dir, 'LLVM', 'bin', 'ld64.lld'),
				os.path.join(tc_dir, 'LLVM', 'bin', 'llvm-strip'),
				os.path.join(tc_dir, 'LLVM', 'bin', 'llvm-symbolizer'),
			]
		for exe in required_execs:
			if not (os.path.isfile(exe) and os.access(exe, os.X_OK)):
				offenders.append(f"  missing or not +x: {exe}")
		required = [
			os.path.join(app_contents, 'Info.plist'),
			os.path.join(app_contents, 'Resources', 'Shalltear.icns'),
			os.path.join(app_contents, 'Resources', 'Lib', 'cmake', 'Shalltear', 'ShalltearConfig.cmake'),
			os.path.join(tc_dir, 'libclang', 'lib', 'libclang.dylib'),
			os.path.join(tc_dir, 'libclang', 'LICENSE.TXT'),
			os.path.join(app_contents, 'Frameworks', 'libdxcompiler.dylib'),
			os.path.join(app_contents, 'Frameworks', 'ShalltearCore.dylib'),
		]
		if bundle_android:
			required.append(os.path.join(tc_dir, 'LLVM', 'LICENSE.TXT'))
	else:
		required = [
			os.path.join(tc_dir, 'LLVM', 'bin', 'x86_64-w64-mingw32-clang++.exe'),
			os.path.join(tc_dir, 'LLVM', 'bin', 'ld.lld.exe'),
			os.path.join(tc_dir, 'LLVM', 'bin', 'lld-link.exe'),
			os.path.join(tc_dir, 'CMake', 'bin', 'cmake.exe'),
			os.path.join(tc_dir, 'Ninja', 'ninja.exe'),
			os.path.join(tc_dir, 'libclang', 'bin', 'libclang.dll'),
			os.path.join(tc_dir, 'libclang', 'LICENSE.TXT'),
		]
	if bundle_dotnet:
		required.append(os.path.join(tc_dir, 'DotNet', 'dotnet' if platform in ('linux', 'macos') else 'dotnet.exe'))
	if bundle_linux and platform == 'windows':
		required.append(os.path.join(
			tc_dir, 'linux-x64', 'sysroot', 'usr', 'include',
			'x86_64-unknown-linux-gnu', 'c++', 'v1', '__config_site'
		))
	offenders += [f"  missing: {path}" for path in required if not os.path.exists(path)]
	if offenders:
		print("Error: the staged toolchain isn't distributable:")
		print('\n'.join(offenders))
		sys.exit(1)
	return executables, staged


def stage_optional_bundles(bundle_dotnet=False, bundle_linux=False, platform='windows'):
	preserve = platform in ('linux', 'macos')
	tc_dir = toolchain_root(platform)
	if bundle_dotnet:
		with open(DOTNET_PIN_PATH, 'r', encoding='utf-8') as f:
			sdk_version = json.load(f)['sdkVersion']
		dotnet_src = os.path.join(PREBUILT_DIR, 'dotnet', sdk_version)
		if not os.path.isdir(dotnet_src):
			print(f"Error: --bundle-dotnet requested but {dotnet_src} is absent.")
			print("  fix: python Scripts/fetch_prebuilt.py --dotnet")
			sys.exit(1)
		count = copy_tree(dotnet_src, os.path.join(tc_dir, 'DotNet'),
						  lambda rel: rel != '.fetched', preserve_symlinks=preserve)
		print(f"  DotNet {count:>5} file(s)")
		nuget_src = os.path.join(PREBUILT_DIR, 'nuget')
		if os.path.isdir(nuget_src):
			nuget_count = copy_tree(nuget_src, os.path.join(tc_dir, 'NuGet'), preserve_symlinks=preserve)
			print(f"  NuGet  {nuget_count:>5} file(s)")
	if (bundle_linux and platform == 'windows') or platform == 'linux':
		linux_src = os.path.join(PREBUILT_DIR, 'linux-x64')
		if not os.path.isdir(linux_src):
			print(f"Error: Linux target pack is required but {linux_src} is absent.")
			print("  fix: python Scripts/fetch_prebuilt.py --toolchain --linux")
			sys.exit(1)
		count = copy_tree(linux_src, os.path.join(tc_dir, 'linux-x64'),
						  lambda rel: rel != '.fetched', preserve_symlinks=preserve)
		print(f"  Linux  {count:>5} file(s)")


def stage_toolchain(bundle_dotnet=False, bundle_linux=False, bundle_android=False, platform='windows'):
	unclassified = []
	libclang_unclassified = []
	preserve = platform in ('linux', 'macos')
	tc_dir = toolchain_root(platform)
	llvm_rules = LLVM_LINUX_RULES if platform == 'linux' else (LLVM_MACOS_RULES if platform == 'macos' else LLVM_RULES)
	sources = {
		'CMake': (os.path.join(PREBUILT_DIR, 'cmake'), lambda rel: rel != '.fetched'),
		'Ninja': (os.path.join(PREBUILT_DIR, 'ninja'), lambda rel: rel != '.fetched'),
		'libclang': (os.path.join(PREBUILT_DIR, 'libclang'),
					 lambda relative: libclang_wanted(relative, libclang_unclassified)),
	}
	if platform != 'macos' or bundle_android:
		sources = {
			'LLVM': (os.path.join(PREBUILT_DIR, 'llvm-mingw'),
					 lambda relative: llvm_wanted(relative, unclassified, llvm_rules)),
			**sources,
		}
	missing = [name for name, (path, _) in sources.items() if not os.path.isdir(path)]
	if missing:
		print(f"Error: the SDK bundles a toolchain and these prebuilts are absent: {', '.join(missing)}")
		print("  fix: python Scripts/fetch_prebuilt.py --toolchain --libclang")
		sys.exit(1)

	for name, (path, wanted) in sources.items():
		count = copy_tree(path, os.path.join(tc_dir, name), wanted, preserve_symlinks=preserve)
		print(f"  {name:<8} {count:>5} file(s)")

	if unclassified:
		rules_name = 'LLVM_LINUX_RULES' if platform == 'linux' else ('LLVM_MACOS_RULES' if platform == 'macos' else 'LLVM_RULES')
		print(f"Error: {len(unclassified)} path(s) in llvm-mingw match no rule in {rules_name}.")
		print("  Likely a toolchain bump. Read each one,")
		print("  decide whether it may ship and under what license, then add a rule")
		print("  (or a name to Scripts/toolchain_sysroot_lib.txt) saying so.")
		for relative in sorted(unclassified)[:40]:
			print(f"    {relative}")
		if len(unclassified) > 40:
			print(f"    ... and {len(unclassified) - 40} more")
		sys.exit(1)

	if libclang_unclassified:
		print(f"Error: {len(libclang_unclassified)} path(s) in libclang match no rule in LIBCLANG_RULES.")
		for relative in sorted(libclang_unclassified)[:40]:
			print(f"    {relative}")
		sys.exit(1)

	stage_optional_bundles(bundle_dotnet=bundle_dotnet, bundle_linux=bundle_linux, platform=platform)

	executables, staged = verify_toolchain(bundle_dotnet=bundle_dotnet, bundle_linux=bundle_linux,
										   bundle_android=bundle_android, platform=platform)
	print(f"  verified {staged} staged file(s) (each has a rule shipping it)")
	print(f"           {executables} of them executables (all on the allowlist)")


def stage_csharp(directory, platform='windows'):
	unclassified = []
	shipped = 0
	for root, _, files in os.walk(directory):
		for file_name in files:
			absolute = os.path.join(root, file_name)
			relative = os.path.relpath(absolute, directory).replace(os.sep, '/')
			rule = classify(relative, CSHARP_RULES)
			if rule is None:
				unclassified.append(relative)
			elif rule.verdict is DROP:
				os.remove(absolute)
			else:
				shipped += 1
	if unclassified:
		print(f"Error: {len(unclassified)} file(s) under CSharp/ match no rule in CSHARP_RULES.")
		print("  Read each one, decide whether it may ship and under what license, then add a rule.")
		for relative in sorted(unclassified):
			print(f"    {relative}")
		sys.exit(1)
	missing = [pattern for rule in CSHARP_RULES if rule.verdict is SHIP for pattern in rule.patterns
			   if '*' not in pattern
			   and (platform == 'windows' or pattern not in CSHARP_WINDOWS_ONLY)
			   and not os.path.exists(os.path.join(directory, pattern))]
	if missing:
		print(f"Error: CSharp/ lacks {', '.join(missing)}")
		sys.exit(1)
	print(f"  CSharp {shipped:>5} file(s)")


def sign_macos_bundle():
	app_path = os.path.join(SDK_DIR, 'Shalltear.app')
	frameworks_dir = os.path.join(app_path, 'Contents', 'Frameworks')
	if os.path.isdir(frameworks_dir):
		for entry in sorted(os.listdir(frameworks_dir)):
			if entry.endswith('.dylib'):
				run_cmd(["codesign", "--force", "--sign", "-", os.path.join(frameworks_dir, entry)], cwd=ROOT_DIR)
	run_cmd(["codesign", "--force", "--sign", "-", app_path], cwd=ROOT_DIR)
	run_cmd(["codesign", "--verify", "--strict", app_path], cwd=ROOT_DIR)


def finish_sdk(platform='windows'):
	if platform == 'linux':
		dxc_path = os.path.join(PREBUILT_DIR, 'dxc', 'lib', 'libdxcompiler.so')
	elif platform == 'macos':
		dxc_path = os.path.join(PREBUILT_DIR, 'dxc', 'lib', 'libdxcompiler.dylib')
	else:
		dxc_path = os.path.join(PREBUILT_DIR, 'dxc', 'bin', 'x64', 'dxcompiler.dll')
	if not os.path.exists(dxc_path):
		print(f"Warning: {os.path.basename(dxc_path)} prebuilt missing (run Scripts/fetch_prebuilt.py)")

	print(f"SDK successfully packaged to: {SDK_DIR}")
	print("  consume it with:  find_package(Shalltear 0.0.0 REQUIRED)")
	print(f"  pointing at:      -DShalltear_ROOT={sdk_content_root(platform)}")
	print(f"  toolchain:        {toolchain_root(platform)} (found before PATH)")

if __name__ == "__main__":
	default_platform = 'windows' if os.name == 'nt' else ('macos' if sys.platform == 'darwin' else 'linux')
	parser = argparse.ArgumentParser(description="Builds the engine's SDK (ShalltearSDK/) and its archive (Dist/)")
	parser.add_argument("--platform", choices=('windows', 'linux', 'macos'), default=default_platform,
						help="host platform SDK to package (default: current host OS)")
	parser.add_argument("--jobs", type=int, help="parallel jobs of each build (the build tool's default if omitted)")
	parser.add_argument("--no-android", action="store_true", help="leave the Android part out")
	parser.add_argument("--no-web", action="store_true", help="leave the Web part out")
	parser.add_argument("--no-ios", action="store_true", help="leave the iOS Device and Simulator parts out (macOS host)")
	parser.add_argument("--bundle-dotnet", action="store_true",
						help="bundle the pinned .NET SDK and offline NuGet cache under Toolchain/")
	parser.add_argument("--bundle-linux", action="store_true",
						help="cross-compile the Linux static player target and bundle the Linux target pack")
	parser.add_argument("--clean-intermediates", action="store_true",
						help="remove each build subdirectory after install to keep peak disk usage low")
	parser.add_argument("--no-archive", action="store_true",
						help="skip creating the Dist/ archive after staging")
	args = parser.parse_args()
	JOBS = args.jobs
	platform = args.platform
	clean_intermediates = args.clean_intermediates

	toolchain.prepare("the SDK package")
	build_android_sdk = not args.no_android
	build_web_sdk = not args.no_web
	build_ios_sdk = (platform == 'macos') and not args.no_ios

	if build_android_sdk and android_missing(platform):
		print("Error: the Android part needs the Android tools and pack. Missing:")
		for path in android_missing(platform):
			print(f"    {path}")
		print("  fix: python Scripts/fetch_prebuilt.py --toolchain --android --accept-android-sdk-license (or pass --no-android)")
		sys.exit(1)
	if build_web_sdk and web_missing():
		print("NOTE: no Web part, the Web tools are missing:")
		for path in web_missing():
			print(f"    {path}")
		print("  fix: python Scripts/fetch_prebuilt.py --toolchain --web (or pass --no-web)\n")
		build_web_sdk = False

	if not args.no_archive and working_tree_dirt():
		print("NOTE: the working tree is dirty -> no archive at the end.\n")

	if os.path.exists(SDK_DIR):
		shutil.rmtree(SDK_DIR)

	print("======== Building Shalltear Engine (SHARED) ========")
	build_engine(is_shared=True, platform=platform, clean_intermediates=clean_intermediates)

	print("\n======== Building Shalltear Engine (STATIC) ========")
	build_engine(is_shared=False, platform=platform, clean_intermediates=clean_intermediates)

	if build_android_sdk:
		for abi in ANDROID_ABIS:
			print(f"\n======== Building Shalltear Engine (Android {abi}, STATIC) ========")
			build_android(abi, platform=platform, clean_intermediates=clean_intermediates)

	if build_web_sdk:
		print("\n======== Building Shalltear Engine (Web, STATIC) ========")
		build_web(platform=platform, clean_intermediates=clean_intermediates)
	if build_ios_sdk:
		for folder, ios_platform in IOS_PLATFORMS:
			print(f"\n======== Building Shalltear Engine (iOS {folder}, STATIC) ========")
			build_ios(folder, ios_platform, clean_intermediates=clean_intermediates)
	if args.bundle_linux and platform == 'windows':
		print("\n======== Building Shalltear Engine (STATIC LINUX) ========")
		build_linux_static(clean_intermediates=clean_intermediates)

	print("\n======== Staging the toolchain ========")
	stage_toolchain(bundle_dotnet=args.bundle_dotnet, bundle_linux=args.bundle_linux,
					bundle_android=build_android_sdk, platform=platform)
	stage_csharp(os.path.join(sdk_content_root(platform), 'CSharp'), platform=platform)
	if build_android_sdk:
		stage_android(platform=platform)
	if build_web_sdk:
		stage_web(web_sdk_root(platform))
	if build_ios_sdk:
		for folder, _ in IOS_PLATFORMS:
			stage_ios(os.path.join(ios_sdk_root(platform), folder), f"iOS/{folder}")
	if platform == 'macos':
		sign_macos_bundle()
	verify_nothing_fetched()

	print("\n======== Finishing SDK ========")
	finish_sdk(platform=platform)

	if not args.no_archive:
		print("\n---- Archiving ----")
		archive_sdk(platform=platform)
