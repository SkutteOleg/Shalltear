import contextlib
import io
import os
import shutil
import sys
import tempfile
from unittest import mock

import build_sdk
import generate_notices

PREBUILT = os.path.join(build_sdk.PREBUILT_DIR, 'llvm-mingw')

GPL_PROFILING = (
	'x86_64-w64-mingw32/lib/gcrt0.o',
	'x86_64-w64-mingw32/lib/gcrt1.o',
	'x86_64-w64-mingw32/lib/gcrt2.o',
	'x86_64-w64-mingw32/lib/libgmon.a',
)

CASES = (
	(GPL_PROFILING[0], build_sdk.DROP, 'gcrt0.o is GPLv2+ and must not travel'),
	(GPL_PROFILING[1], build_sdk.DROP, 'gcrt1.o is GPLv2+ and must not travel'),
	(GPL_PROFILING[2], build_sdk.DROP, 'gcrt2.o is GPLv2+ and must not travel'),
	(GPL_PROFILING[3], build_sdk.DROP, 'libgmon.a carries Red Hat\'s profil.o'),

	('busybox/bin/busybox.exe', build_sdk.DROP, 'busybox is GPLv2'),
	('bin/gendef.exe', build_sdk.DROP, 'gendef is GPLv3'),
	('bin/widl.exe', build_sdk.DROP, 'widl is Wine, LGPL'),
	('bin/mingw32-make.exe', build_sdk.DROP, 'make is GPLv3'),

	('include/amstream.idl', build_sdk.DROP, 'an .idl needs widl, which is not staged'),
	('include/ddk/ntifs.idl', build_sdk.DROP, 'the same, nested'),

	('aarch64-w64-mingw32/lib/libucrt.a', build_sdk.DROP, 'another architecture'),
	('i686-w64-mingw32/lib/libucrt.a', build_sdk.DROP, 'another architecture'),
	('python/lib/python3.14/os.py', build_sdk.DROP, 'the embedded Python'),
	('lib/clang/23/lib/linux/libclang_rt.builtins-x86_64.a', build_sdk.DROP, 'a Linux runtime'),
	('lib/clang/23/lib/windows/libclang_rt.builtins-aarch64.a', build_sdk.DROP, 'foreign compiler-rt'),

	('LICENSE.TXT', build_sdk.SHIP, "LLVM's notice"),
	('bin/x86_64-w64-mingw32-clang++.exe', build_sdk.SHIP, 'the driver a module compile spawns'),
	('bin/ld.lld.exe', build_sdk.SHIP, 'the linker'),
	('bin/clangd.exe', build_sdk.SHIP, 'the matching language server'),
	('bin/libwinpthread-1.dll', build_sdk.SHIP, 'what clang.exe itself imports'),
	('include/windows.h', build_sdk.SHIP, 'the Win32 header set'),
	('include/d3d11.h', build_sdk.SHIP, 'an LGPL header kept (filtering forks the sysroot)'),
	('include/stdarg.h', build_sdk.SHIP, "GCC's GPLv2+ header, kept under its exception"),
	('include/c++/v1/vector', build_sdk.SHIP, 'libc++'),
	('lib/clang/23/include/stddef.h', build_sdk.SHIP, "clang's resource headers"),
	('lib/clang/23/lib/windows/libclang_rt.builtins-x86_64.a', build_sdk.SHIP, 'compiler-rt builtins'),
	('lib/clang/23/lib/x86_64-unknown-linux-gnu/libclang_rt.builtins.a', build_sdk.SHIP, 'Linux cross-target compiler-rt builtins'),
	('lib/clang/23/lib/linux/libclang_rt.builtins-aarch64-android.a', build_sdk.SHIP, 'the Android builtins the pack placed'),
	('lib/clang/23/lib/linux/x86_64/libunwind.a', build_sdk.SHIP, 'the Android unwinder the pack placed'),
	('lib/clang/23/lib/linux/libclang_rt.asan-x86_64.a', build_sdk.DROP, 'a Linux sanitizer runtime'),
	('x86_64-w64-mingw32/lib/crt2.o', build_sdk.SHIP, 'a CRT object every link resolves'),
	('x86_64-w64-mingw32/lib/libkernel32.a', build_sdk.SHIP, 'a Win32 import library'),
	('x86_64-w64-mingw32/lib/libwinstorecompat.a', build_sdk.SHIP, 'MIT, and its notice now travels'),
	('x86_64-w64-mingw32/bin/libc++.dll', build_sdk.SHIP, "a runtime DLL a user's game copies"),
	('x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64.txt', build_sdk.SHIP, 'the mingw-w64 notice'),
	('x86_64-w64-mingw32/share/mingw32/COPYING.LGPLv2.1', build_sdk.SHIP,
	 'the text that notice cites, which no distributor ships'),
	('x86_64-w64-mingw32/share/mingw32/COPYING.GPLv2', build_sdk.SHIP, 'the same, for stdarg.h'),
)

UNGOVERNED = (
	'x86_64-w64-mingw32/lib/libbrandnew.a',
	'x86_64-w64-mingw32/lib/libgomp.a',
	'x86_64-w64-mingw32/lib/gcrt3.o',
	'somethingnew/tool.exe',
	'x86_64-w64-mingw32/include/newheader.h',
)


LINUX_LLVM_CASES = (
	('LICENSE.TXT', build_sdk.SHIP, "LLVM's notice"),
	('bin/clang++', build_sdk.SHIP, 'Linux C++ driver'),
	('bin/ld.lld', build_sdk.SHIP, 'Linux linker'),
	('bin/clangd', build_sdk.SHIP, 'language server'),
	('bin/gendef', build_sdk.DROP, 'GPL tool'),
	('bin/x86_64-w64-mingw32-clang++', build_sdk.DROP, 'MinGW cross-driver not needed on Linux host'),
	('busybox/bin/busybox', build_sdk.DROP, 'GPLv2 busybox'),
	('generic-w64-mingw32/include/windows.h', build_sdk.DROP, 'shared MinGW headers not shipped on Linux host'),
	('x86_64-w64-mingw32/lib/libkernel32.a', build_sdk.DROP, 'MinGW sysroot not shipped on Linux host'),
	('include/windows.h', build_sdk.DROP, 'MinGW headers not shipped on Linux host'),
	('lib/libLLVM-23.so', build_sdk.SHIP, 'LLVM shared runtime'),
	('lib/libc++.so.1', build_sdk.SHIP, 'libc++ shared runtime'),
	('lib/clang/23/include/stddef.h', build_sdk.SHIP, 'clang resource headers'),
	('lib/clang/23/lib/x86_64-unknown-linux-gnu/libclang_rt.builtins.a', build_sdk.SHIP, 'Linux compiler-rt builtins'),
	('lib/clang/23/lib/linux/libclang_rt.builtins-aarch64-android.a', build_sdk.SHIP, 'Android compiler-rt builtins'),
	('lib/clang/23/lib/linux/libclang_rt.builtins-x86_64.a', build_sdk.DROP, 'foreign runtime archive'),
	('lib/libLLVMCore.a', build_sdk.DROP, 'static LLVM archive'),
)


def check_linux_llvm_rules(fail):
	checks = 0
	for relative, expected, why in LINUX_LLVM_CASES:
		rule = build_sdk.classify(relative, build_sdk.LLVM_LINUX_RULES)
		if rule is None or rule.verdict is not expected:
			fail("Linux LLVM %s: expected %s (%s)" % (relative, 'SHIP' if expected else 'DROP', why))
		checks += 1
	for rule in build_sdk.LLVM_LINUX_RULES:
		if rule.verdict is build_sdk.SHIP and rule.license != build_sdk.LLVM_LICENSE:
			fail("a Linux LLVM rule ships under undeclared license %r" % rule.license)
		if rule.verdict is build_sdk.DROP and rule.license:
			fail("a Linux LLVM DROP rule names a license %r" % rule.license)
		if not rule.why.strip():
			fail("a Linux LLVM rule carries no reason: %r" % (rule.patterns[:2],))
		checks += 1
	return checks


MACOS_LLVM_CASES = (
	('LICENSE.TXT', build_sdk.SHIP, "LLVM's notice"),
	('bin/clang++', build_sdk.SHIP, 'macOS Android C++ cross-compiler'),
	('bin/clang-23', build_sdk.SHIP, 'macOS Android compiler binary'),
	('bin/ld.lld', build_sdk.SHIP, 'ELF linker'),
	('bin/ld64.lld', build_sdk.SHIP, 'NativeAOT lld probe symlink on macOS'),
	('bin/llvm-strip', build_sdk.SHIP, 'Android library stripper'),
	('bin/llvm-symbolizer', build_sdk.SHIP, 'Android crash symbolizer'),
	('bin/clangd', build_sdk.DROP, 'not needed for Android builds on macOS'),
	('bin/gendef', build_sdk.DROP, 'GPL tool'),
	('bin/x86_64-w64-mingw32-clang++', build_sdk.DROP, 'MinGW cross-driver not needed on macOS'),
	('generic-w64-mingw32/include/windows.h', build_sdk.DROP, 'MinGW headers not shipped on macOS'),
	('x86_64-w64-mingw32/lib/libkernel32.a', build_sdk.DROP, 'MinGW sysroot not shipped on macOS'),
	('lib/libLLVM.23.1.dylib', build_sdk.SHIP, 'LLVM shared runtime'),
	('lib/libclang-cpp.23.1.dylib', build_sdk.SHIP, 'Clang shared runtime'),
	('lib/liblldb.23.1.1.dylib', build_sdk.DROP, 'debugger library not shipped'),
	('lib/clang/23/include/stddef.h', build_sdk.SHIP, 'clang resource headers'),
	('lib/clang/23/lib/linux/libclang_rt.builtins-aarch64-android.a', build_sdk.SHIP, 'Android compiler-rt builtins'),
	('lib/clang/23/lib/linux/aarch64/libunwind.a', build_sdk.SHIP, 'Android unwinder'),
	('lib/clang/23/lib/windows/libclang_rt.builtins-x86_64.a', build_sdk.DROP, 'foreign runtime archive'),
)


def check_macos_llvm_rules(fail):
	checks = 0
	for relative, expected, why in MACOS_LLVM_CASES:
		rule = build_sdk.classify(relative, build_sdk.LLVM_MACOS_RULES)
		if rule is None or rule.verdict is not expected:
			fail("macOS LLVM %s: expected %s (%s)" % (relative, 'SHIP' if expected else 'DROP', why))
		checks += 1
	for rule in build_sdk.LLVM_MACOS_RULES:
		if rule.verdict is build_sdk.SHIP and rule.license != build_sdk.LLVM_LICENSE:
			fail("a macOS LLVM rule ships under undeclared license %r" % rule.license)
		if rule.verdict is build_sdk.DROP and rule.license:
			fail("a macOS LLVM DROP rule names a license %r" % rule.license)
		if not rule.why.strip():
			fail("a macOS LLVM rule carries no reason: %r" % (rule.patterns[:2],))
		checks += 1
	return checks


def check_rules(fail):
	checks = 0
	for relative, expected, why in CASES:
		rule = build_sdk.classify(relative)
		if rule is None:
			fail("%s: no rule classifies it (%s)" % (relative, why))
		elif rule.verdict is not expected:
			fail("%s: expected %s, got %s -> %s" % (
				relative, 'SHIP' if expected else 'DROP',
				'SHIP' if rule.verdict else 'DROP', why))
		checks += 1

	for relative in UNGOVERNED:
		rule = build_sdk.classify(relative)
		if rule is not None:
			fail("%s: a path nothing should govern matched %r. An unknown file "
				 "must stop the package (not be %s)"
				 % (relative, rule.patterns[:2], 'shipped' if rule.verdict else 'dropped'))
		checks += 1

	for relative in GPL_PROFILING:
		name = relative.rsplit('/', 1)[-1]
		if name in build_sdk.SYSROOT_LIB_INVENTORY:
			fail("%s is in Scripts/toolchain_sysroot_lib.txt. It is GPLv2+ and "
				 "must never be listed there" % name)
		checks += 1

	declared = {build_sdk.LLVM_LICENSE, build_sdk.MINGW_HEADERS_LICENSE,
				build_sdk.MINGW_RUNTIME_LICENSE}
	for rule in build_sdk.LLVM_RULES:
		if rule.verdict is build_sdk.SHIP and rule.license not in declared:
			fail("a rule ships under an undeclared license %r. Add the Component "
				 "to Scripts/generate_notices.py first" % rule.license)
		if rule.verdict is build_sdk.DROP and rule.license:
			fail("a DROP rule names a license %r, which reads as if it ships" % rule.license)
		if not rule.why.strip():
			fail("a rule carries no reason: %r" % (rule.patterns[:2],))
		checks += 1

	names = " ".join(c.name for c in generate_notices.COMPONENTS).lower()
	for token in ('clang', 'libclang', 'mingw-w64 headers', 'winstorecompat', 'cmake', 'ninja', 'roslyn'):
		if token not in names:
			fail("no notices Component mentions %r, yet the SDK stages it" % token)
		checks += 1
	return checks


CSHARP_CASES = (
	('Shalltear.Runtime.dll', build_sdk.SHIP),
	('Shalltear.Runtime.xml', build_sdk.SHIP),
	('Shalltear.Runtime.runtimeconfig.json', build_sdk.SHIP),
	('Shalltear.Physics3D.dll', build_sdk.SHIP),
	('Shalltear.Physics3D.xml', build_sdk.SHIP),
	('Shalltear.Audio.dll', build_sdk.SHIP),
	('Shalltear.Audio.xml', build_sdk.SHIP),
	('Shalltear.Animation.dll', build_sdk.SHIP),
	('Shalltear.Animation.xml', build_sdk.SHIP),
	('Shalltear.Network.dll', build_sdk.SHIP),
	('Shalltear.Network.xml', build_sdk.SHIP),
	('Shalltear.PostProcessing.dll', build_sdk.SHIP),
	('Shalltear.PostProcessing.xml', build_sdk.SHIP),
	('Shalltear.VisualEffects.dll', build_sdk.SHIP),
	('Shalltear.VisualEffects.xml', build_sdk.SHIP),
	('Shalltear.ImportPipeline.dll', build_sdk.SHIP),
	('Shalltear.ImportPipeline.xml', build_sdk.SHIP),
	('Shalltear.Editor.dll', build_sdk.SHIP),
	('Shalltear.Editor.xml', build_sdk.SHIP),
	('Shalltear.Terrain.dll', build_sdk.SHIP),
	('Shalltear.Terrain.xml', build_sdk.SHIP),
	('Shalltear.TerrainPhysics3D.dll', build_sdk.SHIP),
	('Shalltear.TerrainPhysics3D.xml', build_sdk.SHIP),
	('Shalltear.TerrainEditor.dll', build_sdk.SHIP),
	('Shalltear.TerrainEditor.xml', build_sdk.SHIP),
	('Shalltear.Generators.dll', build_sdk.SHIP),
	('Renamer/Shalltear.Renamer.dll', build_sdk.SHIP),
	('Renamer/Shalltear.Renamer.runtimeconfig.json', build_sdk.SHIP),
	('Renamer/Mono.Cecil.dll', build_sdk.SHIP),
	('Renamer/Mono.Cecil.Rocks.dll', build_sdk.SHIP),
	('Refactor/Shalltear.Refactor.dll', build_sdk.SHIP),
	('Refactor/Shalltear.Refactor.runtimeconfig.json', build_sdk.SHIP),
	('Refactor/Microsoft.CodeAnalysis.dll', build_sdk.SHIP),
	('Refactor/Microsoft.CodeAnalysis.CSharp.dll', build_sdk.SHIP),
	('HeaderBinder/Shalltear.HeaderBinder.dll', build_sdk.SHIP),
	('HeaderBinder/Shalltear.HeaderBinder.runtimeconfig.json', build_sdk.SHIP),
	('native/CRTShim.obj', build_sdk.SHIP),
	('native/CRTShimStatic.obj', build_sdk.SHIP),
	('native/WebNativeAOTShim.cpp', build_sdk.SHIP),
	('native/libs/clang_rt.builtins-x86_64.lib', build_sdk.SHIP),
	('native/libs/kernel32.lib', build_sdk.SHIP),
	('Shalltear.Conformance.dll', build_sdk.DROP),
	('Shalltear.Conformance.Audio.dll', build_sdk.DROP),
	('Shalltear.Conformance.Editor.dll', build_sdk.DROP),
)

CSHARP_UNGOVERNED = (
	'Mono.Cecil.dll',
	'Renamer/Shalltear.Renamer.pdb',
	'Renamer/Shalltear.Renamer.deps.json',
	'Refactor/Shalltear.Refactor.pdb',
	'Refactor/Shalltear.Refactor.deps.json',
	'HeaderBinder/Shalltear.HeaderBinder.pdb',
	'HeaderBinder/Shalltear.HeaderBinder.deps.json',
	'Microsoft.CodeAnalysis.dll',
	'Shalltear.Runtime.deps.json',
	'Shalltear.Runtime.pdb',
	'Shalltear.Physics3D.pdb',
	'Shalltear.Physics3D.deps.json',
	'ref/Shalltear.Runtime.dll',
	'native/libs/kernel32.a',
	'native/lld-link.exe',
	'aot/Shalltear.ConformanceAOT.dll',
)

CSHARP_LICENSES = (
	build_sdk.ENGINE_LICENSE,
	build_sdk.LLVM_LICENSE,
	build_sdk.MINGW_RUNTIME_LICENSE,
	build_sdk.MONO_CECIL_LICENSE,
	build_sdk.ROSLYN_LICENSE,
)

LIBCLANG_CASES = (
	('LICENSE.TXT', build_sdk.SHIP),
	('bin/libclang.dll', build_sdk.SHIP),
	('lib/libclang.so', build_sdk.SHIP),
	('lib/libclang.so.23.1', build_sdk.SHIP),
	('lib/libLLVM.so.23.1', build_sdk.SHIP),
	('lib/libc++.so.1', build_sdk.SHIP),
	('lib/libclang.dylib', build_sdk.SHIP),
	('lib/libclang-cpp.23.1.dylib', build_sdk.DROP),
	('lib/libclang-cpp.dylib', build_sdk.DROP),
	('bin/clang-format', build_sdk.DROP),
	('python/clang/cindex.py', build_sdk.DROP),
	('.fetched', build_sdk.DROP),
)

LIBCLANG_UNGOVERNED = (
	'bin/clang.exe',
	'lib/libLLVM.a',
	'include/clang-c/Index.h',
)


def check_libclang_rules(fail):
	checks = 0
	for relative, expected in LIBCLANG_CASES:
		rule = build_sdk.classify(relative, build_sdk.LIBCLANG_RULES)
		if rule is None or rule.verdict is not expected:
			fail("libclang/%s: expected %s" % (relative, 'SHIP' if expected else 'DROP'))
		checks += 1
	for relative in LIBCLANG_UNGOVERNED:
		if build_sdk.classify(relative, build_sdk.LIBCLANG_RULES) is not None:
			fail("libclang/%s: an unknown file must stop the package" % relative)
		checks += 1
	libclang_prebuilt = os.path.join(build_sdk.PREBUILT_DIR, 'libclang')
	if os.path.isdir(libclang_prebuilt):
		unclassified = []
		for directory, _, files in os.walk(libclang_prebuilt):
			for name in files:
				relative = os.path.relpath(os.path.join(directory, name), libclang_prebuilt).replace(os.sep, '/')
				if build_sdk.classify(relative, build_sdk.LIBCLANG_RULES) is None:
					unclassified.append(relative)
		if unclassified:
			fail("%d path(s) in External/Prebuilt/libclang match no rule: %s"
				 % (len(unclassified), ', '.join(sorted(unclassified)[:5])))
		checks += 1
	return checks


def check_csharp_rules(fail):
	checks = 0
	for relative, expected in CSHARP_CASES:
		rule = build_sdk.classify(relative, build_sdk.CSHARP_RULES)
		if rule is None or rule.verdict is not expected:
			fail("CSharp/%s: expected %s" % (relative, 'SHIP' if expected else 'DROP'))
		checks += 1
	for relative in CSHARP_UNGOVERNED:
		if build_sdk.classify(relative, build_sdk.CSHARP_RULES) is not None:
			fail("CSharp/%s: an unknown file must stop the package" % relative)
		checks += 1
	for rule in build_sdk.CSHARP_RULES:
		if rule.verdict is build_sdk.SHIP and rule.license not in CSHARP_LICENSES:
			fail("a CSharp/ rule ships under %r. Add the Component to Scripts/generate_notices.py first" % rule.license)
		checks += 1
	builtins = build_sdk.classify('native/libs/clang_rt.builtins-x86_64.lib', build_sdk.CSHARP_RULES)
	if builtins is None or builtins.license != build_sdk.LLVM_LICENSE:
		fail("compiler-rt's builtins ship under LLVM's license, not the import libs'")
	checks += 1

	def staged(names, platform='windows'):
		directory = tempfile.mkdtemp()
		for name in names:
			target = os.path.join(directory, name)
			os.makedirs(os.path.dirname(target), exist_ok=True)
			with open(target, 'w', encoding='utf-8') as out:
				out.write(name)
		left = None
		try:
			with contextlib.redirect_stdout(io.StringIO()):
				build_sdk.stage_csharp(directory, platform=platform)
			left = sorted(os.path.relpath(os.path.join(root, name), directory).replace(os.sep, '/')
						  for root, _, files in os.walk(directory) for name in files)
		except SystemExit:
			pass
		finally:
			shutil.rmtree(directory, True)
		return left

	built = [relative for relative, _ in CSHARP_CASES]
	shipped = sorted(relative for relative, verdict in CSHARP_CASES if verdict is build_sdk.SHIP)
	if staged(built) != shipped:
		fail("staging CSharp/ should leave %s" % ', '.join(shipped))
	if staged(built + ['Mono.Cecil.dll']) is not None:
		fail("staging CSharp/ accepted a file no rule governs")
	if staged(built[1:]) is not None:
		fail("staging CSharp/ accepted a build without %s" % built[0])
	if staged([name for name in built if name != 'native/CRTShim.obj']) is not None:
		fail("staging CSharp/ accepted a build without the link shim")
	if staged([name for name in built if name != 'native/CRTShimStatic.obj']) is not None:
		fail("staging CSharp/ accepted a build without the static link shim")
	linux_built = [name for name in built if name not in build_sdk.CSHARP_WINDOWS_ONLY and not name.startswith('native/libs/')]
	linux_shipped = sorted(name for name in shipped if name not in build_sdk.CSHARP_WINDOWS_ONLY and not name.startswith('native/libs/'))
	if staged(linux_built, platform='linux') != linux_shipped:
		fail("staging Linux CSharp/ should succeed without Windows shims/import libs")
	if staged(linux_built, platform='macos') != linux_shipped:
		fail("staging macOS CSharp/ should succeed without Windows shims/import libs")
	if staged([name for name in linux_built if name != 'native/WebNativeAOTShim.cpp'], platform='linux') is not None:
		fail("staging Linux CSharp/ accepted a build without native/WebNativeAOTShim.cpp")
	return checks + 8


def check_real_tree(fail):
	checks = 0
	is_macos = sys.platform == 'darwin'
	is_linux = os.name != 'nt' and not is_macos
	rules = build_sdk.LLVM_MACOS_RULES if is_macos else (build_sdk.LLVM_LINUX_RULES if is_linux else build_sdk.LLVM_RULES)
	unclassified, shipped = [], 0
	for directory, _, files in os.walk(PREBUILT):
		for name in files:
			relative = os.path.relpath(os.path.join(directory, name), PREBUILT).replace(os.sep, '/')
			rule = build_sdk.classify(relative, rules)
			if rule is None:
				unclassified.append(relative)
			elif rule.verdict is build_sdk.SHIP:
				shipped += 1
	if unclassified:
		fail("%d path(s) in the fetched llvm-mingw match no rule, starting with %s. "
			 "Run with --list-unclassified" % (len(unclassified), ', '.join(sorted(unclassified)[:3])))
	checks += 1

	for relative in GPL_PROFILING:
		if not os.path.exists(os.path.join(PREBUILT, relative.replace('/', os.sep))):
			continue
		rule = build_sdk.classify(relative, rules)
		if rule is None or rule.verdict is not build_sdk.DROP:
			fail("%s exists in the prebuilt and isn't dropped" % relative)
		checks += 1

	if not is_linux and not is_macos:
		share = os.path.join(PREBUILT, 'x86_64-w64-mingw32', 'share', 'mingw32')
		for name in ('COPYING.LGPLv2.1', 'COPYING.GPLv2'):
			if not os.path.exists(os.path.join(share, name)):
				fail("%s isn't staged. Run python Scripts/fetch_prebuilt.py --toolchain" % name)
			checks += 1

	floor = 200 if (is_linux or is_macos) else 4000
	if shipped < floor:
		fail("only %d files classify as shipped. The rules can't be describing "
			 "a working toolchain" % shipped)
	checks += 1
	print("  classified %d files, %d of them shipped" % (
		sum(len(f) for _, _, f in os.walk(PREBUILT)), shipped))
	return checks


def list_unclassified():
	if not os.path.isdir(PREBUILT):
		print("the prebuilt is absent: python Scripts/fetch_prebuilt.py --toolchain")
		return 1
	rules = build_sdk.LLVM_MACOS_RULES if sys.platform == 'darwin' else (build_sdk.LLVM_LINUX_RULES if os.name != 'nt' else build_sdk.LLVM_RULES)
	found = []
	for directory, _, files in os.walk(PREBUILT):
		for name in files:
			relative = os.path.relpath(os.path.join(directory, name), PREBUILT).replace(os.sep, '/')
			if build_sdk.classify(relative, rules) is None:
				found.append(relative)
	for relative in sorted(found):
		print(relative)
	print("%d unclassified" % len(found), file=sys.stderr)
	return 0


ANDROID_PACK_CASES = (
	('include/c++/v1/vector', build_sdk.SHIP),
	('include/c++/v1/__config_site', build_sdk.SHIP),
	('include/unwind.h', build_sdk.SHIP),
	('include/mach-o/compact_unwind_encoding.h', build_sdk.SHIP),
	('lib/libc++.a', build_sdk.SHIP),
	('lib/libunwind.a', build_sdk.SHIP),
	('lib/libc++experimental.a', build_sdk.DROP),
	('lib/libc++.modules.json', build_sdk.DROP),
	('share/libc++/v1/std.cppm', build_sdk.DROP),
	('lib/linux/libclang_rt.builtins-x86_64-android.a', build_sdk.DROP),
)

ANDROID_PACK_UNGOVERNED = (
	'lib/libbrandnew.a',
	'include/newheader.h',
	'bin/clang',
)

ANDROID_SDK_CASES = (
	('Lib/ShalltearCore.a', build_sdk.SHIP),
	('Lib/cmake/Shalltear/ShalltearConfig.cmake', build_sdk.SHIP),
	('Lib/cmake/Shalltear/Toolchains/AndroidVersions.json', build_sdk.SHIP),
	('Include/Shalltear/Core/Application.h', build_sdk.SHIP),
	('PlayerSource/Platform/Android/AndroidEntry.cpp', build_sdk.SHIP),
	('Packages/Audio/package.json', build_sdk.SHIP),
	('bin/Android/classes.dex', build_sdk.SHIP),
	('bin/Android/shalltear-player.jar', build_sdk.SHIP),
	('THIRD-PARTY-NOTICES-Android.txt', build_sdk.SHIP),
	('THIRD-PARTY-NOTICES-Web.txt', build_sdk.SHIP),
	('EngineAssets/Shaders/Common.hlsl', build_sdk.DROP),
)

ANDROID_SDK_UNGOVERNED = (
	'dxcompiler.dll',
	'Shalltear',
	'bin/Android/classes.dex.map',
	'Lib/libnew.so',
)


def check_android_rules(fail):
	checks = 0
	for rules, cases, ungoverned, label in ((build_sdk.ANDROID_PACK_RULES, ANDROID_PACK_CASES, ANDROID_PACK_UNGOVERNED, 'the pack'),
											(build_sdk.ANDROID_SDK_RULES, ANDROID_SDK_CASES, ANDROID_SDK_UNGOVERNED, 'Android/<abi>')):
		for relative, expected in cases:
			rule = build_sdk.classify(relative, rules)
			if rule is None or rule.verdict is not expected:
				fail("%s %s: expected %s" % (label, relative, 'SHIP' if expected else 'DROP'))
			checks += 1
		for relative in ungoverned:
			if build_sdk.classify(relative, rules) is not None:
				fail("%s %s: an unknown file must stop the package" % (label, relative))
			checks += 1
		for rule in rules:
			if rule.verdict is build_sdk.SHIP and rule.license not in (build_sdk.LLVM_LICENSE, build_sdk.ENGINE_LICENSE,
																	 build_sdk.ENGINE_RUNTIME_LICENSE):
				fail("a %s rule ships under %r. Add the Component to Scripts/generate_notices.py first" % (label, rule.license))
			if rule.verdict is build_sdk.DROP and rule.license:
				fail("a DROP rule of %s has a license %r" % (label, rule.license))
			checks += 1

	directory = tempfile.mkdtemp()
	try:
		for relative in ('Android/x86_64/Lib/ShalltearCore.a', 'Toolchain/Android/pack/x86_64/lib/libc++.a', 'Toolchain/LLVM/bin/clang.exe',
						 'ndk/30.0/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/libc.so', 'Android/arm64-v8a/jdk/bin/java'):
			target = os.path.join(directory, relative)
			os.makedirs(os.path.dirname(target), exist_ok=True)
			with open(target, 'w', encoding='utf-8') as out:
				out.write(relative)
		found = build_sdk.fetched_paths(directory)
	finally:
		shutil.rmtree(directory, True)
	if found != ['Android/arm64-v8a/jdk/bin/java', 'ndk/30.0/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/libc.so']:
		fail("only files under a fetched folder (ndk/, jdk/) should fail the package: got %r" % (found,))
	checks += 1
	return checks


WEB_SDK_CASES = (
	('Lib/ShalltearCore.a', build_sdk.SHIP),
	('Lib/CSharp.a', build_sdk.SHIP),
	('Lib/freetype.a', build_sdk.SHIP),
	('Lib/cmake/Shalltear/ShalltearConfig.cmake', build_sdk.SHIP),
	('Lib/cmake/Shalltear/Toolchains/Web.cmake', build_sdk.SHIP),
	('Lib/cmake/Shalltear/Toolchains/WebRules.cmake', build_sdk.SHIP),
	('Lib/cmake/Shalltear/Toolchains/WebVersions.json', build_sdk.SHIP),
	('Include/Shalltear/Core/Application.h', build_sdk.SHIP),
	('PlayerSource/Platform/Web/WebEntry.cpp', build_sdk.SHIP),
	('Packages/Audio/package.json', build_sdk.SHIP),
	('bin/Web/ShalltearHost.js', build_sdk.SHIP),
	('bin/Web/ShalltearPage.js', build_sdk.SHIP),
	('bin/Web/WebAudioHost.js', build_sdk.SHIP),
	('bin/Web/WebCSharpHost.js', build_sdk.SHIP),
	('bin/Web/WebNetworkHost.js', build_sdk.SHIP),
	('LICENSE.txt', build_sdk.SHIP),
	('THIRD-PARTY-NOTICES-Web.txt', build_sdk.SHIP),
	('EngineAssets/Templates/Web/index.html', build_sdk.DROP),
	('EngineAssets/Shaders/Common.hlsl', build_sdk.DROP),
)

WEB_SDK_UNGOVERNED = (
	'bin/Web/ShalltearTests.js',
	'bin/Android/classes.dex',
	'dxcompiler.dll',
	'Shalltear',
	'Lib/libnew.so',
)


def staged_web(names):
	directory = tempfile.mkdtemp()
	for name in names:
		target = os.path.join(directory, name)
		os.makedirs(os.path.dirname(target), exist_ok=True)
		with open(target, 'w', encoding='utf-8') as out:
			out.write(name)
	left = None
	try:
		with contextlib.redirect_stdout(io.StringIO()):
			build_sdk.stage_web(directory)
		left = sorted(os.path.relpath(os.path.join(root, name), directory).replace(os.sep, '/')
					  for root, _, files in os.walk(directory) for name in files)
	except SystemExit:
		pass
	finally:
		shutil.rmtree(directory, True)
	return left


def check_web_rules(fail):
	checks = 0
	for relative, expected in WEB_SDK_CASES:
		rule = build_sdk.classify(relative, build_sdk.WEB_SDK_RULES)
		if rule is None or rule.verdict is not expected:
			fail("Web %s: expected %s" % (relative, 'SHIP' if expected else 'DROP'))
		checks += 1
	for relative in WEB_SDK_UNGOVERNED:
		if build_sdk.classify(relative, build_sdk.WEB_SDK_RULES) is not None:
			fail("Web %s: an unknown file must stop the package" % relative)
		checks += 1
	for rule in build_sdk.WEB_SDK_RULES:
		if rule.verdict is build_sdk.SHIP and rule.license not in (build_sdk.ENGINE_LICENSE, build_sdk.ENGINE_WEB_RUNTIME_LICENSE):
			fail("a Web rule ships under %r. Add the Component to Scripts/generate_notices.py first" % rule.license)
		if rule.verdict is build_sdk.DROP and rule.license:
			fail("a DROP rule of Web has a license %r" % rule.license)
		if not rule.why.strip():
			fail("a Web rule carries no reason: %r" % (rule.patterns[:2],))
		checks += 1

	built = [relative for relative, _ in WEB_SDK_CASES]
	shipped = sorted(relative for relative, verdict in WEB_SDK_CASES if verdict is build_sdk.SHIP)
	if staged_web(built) != shipped:
		fail("staging Web should leave %s" % ', '.join(shipped))
	if staged_web(built + ['bin/Web/ShalltearTests.js']) is not None:
		fail("staging Web accepted a file no rule governs")
	for required in build_sdk.WEB_REQUIRED:
		if staged_web([name for name in built if name != required]) is not None:
			fail("staging Web accepted a build without %s" % required)
		checks += 1

	directory = tempfile.mkdtemp()
	try:
		for relative in ('Web/Lib/ShalltearCore.a', 'Web/bin/Web/ShalltearHost.js', 'Toolchain/LLVM/bin/clang.exe',
						 'Web/emscripten/7.0.1/emscripten/emcc.py', 'node/24.19.0/node.exe', 'Include/Shalltear/Core/Node.h'):
			target = os.path.join(directory, relative)
			os.makedirs(os.path.dirname(target), exist_ok=True)
			with open(target, 'w', encoding='utf-8') as out:
				out.write(relative)
		found = build_sdk.fetched_paths(directory, build_sdk.WEB_TOOL_FOLDERS)
		with mock.patch.object(build_sdk, 'SDK_DIR', directory), contextlib.redirect_stdout(io.StringIO()) as printed:
			try:
				build_sdk.verify_nothing_fetched()
				refused = False
			except SystemExit:
				refused = True
	finally:
		shutil.rmtree(directory, True)
	if found != ['Web/emscripten/7.0.1/emscripten/emcc.py', 'node/24.19.0/node.exe']:
		fail("only files under a Web tool's folder should fail the package: got %r" % (found,))
	if not refused or 'Web tools' not in printed.getvalue():
		fail("a Web tool's file in the package must stop it with a line naming the Web tools")
	return checks + 5


IOS_SDK_CASES = (
	('Lib/ShalltearCore.a', build_sdk.SHIP),
	('Lib/CSharp.a', build_sdk.SHIP),
	('Lib/mbedtls.a', build_sdk.SHIP),
	('Lib/cmake/Shalltear/ShalltearConfig.cmake', build_sdk.SHIP),
	('Lib/cmake/Shalltear/Toolchains/IOS.cmake', build_sdk.SHIP),
	('Include/Shalltear/Core/Application.h', build_sdk.SHIP),
	('PlayerSource/Platform/iOS/iOSEntry.mm', build_sdk.SHIP),
	('Packages/Audio/package.json', build_sdk.SHIP),
	('LICENSE.txt', build_sdk.SHIP),
	('THIRD-PARTY-NOTICES-Runtime.txt', build_sdk.SHIP),
	('EngineAssets/Shaders/Common.hlsl', build_sdk.DROP),
)

IOS_SDK_UNGOVERNED = (
	'libdxcompiler.dylib',
	'Shalltear',
	'Lib/ShalltearCore.dylib',
)


def staged_ios(names):
	directory = tempfile.mkdtemp()
	for name in names:
		target = os.path.join(directory, name)
		os.makedirs(os.path.dirname(target), exist_ok=True)
		with open(target, 'w', encoding='utf-8') as out:
			out.write(name)
	left = None
	try:
		with contextlib.redirect_stdout(io.StringIO()):
			build_sdk.stage_ios(directory, 'iOS/iphoneos-arm64')
		left = sorted(os.path.relpath(os.path.join(root, name), directory).replace(os.sep, '/')
					  for root, _, files in os.walk(directory) for name in files)
	except SystemExit:
		pass
	finally:
		shutil.rmtree(directory, True)
	return left


def check_ios_rules(fail):
	checks = 0
	for relative, expected in IOS_SDK_CASES:
		rule = build_sdk.classify(relative, build_sdk.IOS_SDK_RULES)
		if rule is None or rule.verdict is not expected:
			fail("iOS %s: expected %s" % (relative, 'SHIP' if expected else 'DROP'))
		checks += 1
	for relative in IOS_SDK_UNGOVERNED:
		if build_sdk.classify(relative, build_sdk.IOS_SDK_RULES) is not None:
			fail("iOS %s: an unknown file must stop the package" % relative)
		checks += 1
	for rule in build_sdk.IOS_SDK_RULES:
		if rule.verdict is build_sdk.SHIP and rule.license not in (build_sdk.ENGINE_LICENSE, build_sdk.ENGINE_APPLE_RUNTIME_LICENSE):
			fail("an iOS rule ships under %r. Add the Component to Scripts/generate_notices.py first" % rule.license)
		if rule.verdict is build_sdk.DROP and rule.license:
			fail("a DROP rule of iOS has a license %r" % rule.license)
		if not rule.why.strip():
			fail("an iOS rule carries no reason: %r" % (rule.patterns[:2],))
		checks += 1

	built = [relative for relative, _ in IOS_SDK_CASES]
	shipped = sorted(relative for relative, verdict in IOS_SDK_CASES if verdict is build_sdk.SHIP)
	if staged_ios(built) != shipped:
		fail("staging iOS should leave %s" % ', '.join(shipped))
	if staged_ios(built + ['libdxcompiler.dylib']) is not None:
		fail("staging iOS accepted a file no rule governs")
	for required in build_sdk.IOS_REQUIRED:
		if staged_ios([name for name in built if name != required]) is not None:
			fail("staging iOS accepted a build without %s" % required)
		checks += 1
	return checks + 2


def check_real_pack(fail):
	checks = 0
	for abi in build_sdk.ANDROID_ABIS:
		pack = os.path.join(build_sdk.ANDROID_TOOLS_DIR, 'pack', abi)
		if not os.path.isdir(pack):
			continue
		unclassified = []
		for directory, _, files in os.walk(pack):
			for name in files:
				relative = os.path.relpath(os.path.join(directory, name), pack).replace(os.sep, '/')
				if build_sdk.classify(relative, build_sdk.ANDROID_PACK_RULES) is None:
					unclassified.append(relative)
		if unclassified:
			fail("%d path(s) in the fetched pack (%s) match no rule, starting with %s" % (len(unclassified), abi, ', '.join(sorted(unclassified)[:3])))
		checks += 1
	return checks


def check_archive_pruning(fail):
	keeping = 'Shalltear-dev-3ec63f529c4c-windows-x64.zip'
	cases = (
		('Shalltear-dev-d1665b421639-windows-x64.zip', True, "an earlier commit's archive"),
		(keeping, False, 'the archive just written gets published'),
		('notes.txt', False, 'this script did not write it'),
		('Shalltear-1.0-windows-x64.zip', False, 'a release name this script does not compose'),
		('Shalltear-dev-SOMETHINGELSE-windows-x64.zip', False, 'not a commit hash'),
		('Shalltear-dev-d1665b421639-linux-x64.zip', False, 'another platform, not ours to remove'),
	)
	names = [name for name, _, _ in cases]
	removed = set(build_sdk.superseded_archives(names, keeping))
	for name, expected, why in cases:
		if (name in removed) is not expected:
			fail("%s: expected it to be %s -> %s"
				 % (name, 'removed' if expected else 'kept', why))

	survivors = [name for name in names
				 if name not in removed and build_sdk.ARCHIVE_NAME.match(name)]
	if survivors != [keeping]:
		fail("Dist/ would hold %r. The publisher accepts only one" % survivors)

	linux_keep = 'Shalltear-dev-3ec63f529c4c-linux-x64.tar.gz'
	linux_names = [
		'Shalltear-dev-d1665b421639-linux-x64.tar.gz',
		linux_keep,
		keeping,
		'notes.txt',
	]
	if build_sdk.superseded_archives(linux_names, linux_keep, build_sdk.LINUX_ARCHIVE_NAME) != ['Shalltear-dev-d1665b421639-linux-x64.tar.gz']:
		fail("Linux archive pruning should remove only superseded linux-x64 .tar.gz archives")

	macos_keep = 'Shalltear-dev-3ec63f529c4c-macos-arm64.tar.gz'
	macos_names = [
		'Shalltear-dev-d1665b421639-macos-arm64.tar.gz',
		macos_keep,
		linux_keep,
		keeping,
	]
	if build_sdk.superseded_archives(macos_names, macos_keep, build_sdk.MACOS_ARCHIVE_NAME) != ['Shalltear-dev-d1665b421639-macos-arm64.tar.gz']:
		fail("macOS archive pruning should remove only superseded macos-arm64 .tar.gz archives")

	parts = build_sdk.archive_parts([('Android/x86_64/Lib/ShalltearCore.a', 10), ('Android/arm64-v8a/Lib/ShalltearCore.a', 6),
									 ('iOS/iphoneos-arm64/Lib/ShalltearCore.a', 8),
									 ('Toolchain/Android/pack/x86_64/lib/libc++.a', 3), ('Toolchain/LLVM/bin/clang.exe', 7),
									 ('Shalltear.exe', 2), ('Static/Lib/ShalltearCore.a', 4), ('Static/Include/Shalltear.h', 1)])
	if parts != [('Android/x86_64', 10), ('iOS/iphoneos-arm64', 8), ('Toolchain/LLVM', 7), ('Android/arm64-v8a', 6), ('Static', 5), ('Toolchain/Android', 3),
				 ('(top level)', 2)]:
		fail("the archive's parts, largest first, by ABI and toolchain: got %r" % (parts,))
	return len(cases) + 4


def check_macos_bundle_verification(fail):
	directory = tempfile.mkdtemp()
	checks = 0
	try:
		app = 'Shalltear.app/Contents'
		files = {
			f'{app}/MacOS/Shalltear': True,
			f'{app}/Info.plist': False,
			f'{app}/Frameworks/ShalltearCore.dylib': False,
			f'{app}/Frameworks/libdxcompiler.dylib': False,
			f'{app}/Resources/Shalltear.icns': False,
			f'{app}/Resources/Lib/cmake/Shalltear/ShalltearConfig.cmake': False,
			f'{app}/Resources/Toolchain/CMake/bin/cmake': True,
			f'{app}/Resources/Toolchain/Ninja/ninja': True,
			f'{app}/Resources/Toolchain/libclang/lib/libclang.dylib': False,
			f'{app}/Resources/Toolchain/libclang/LICENSE.TXT': False,
		}
		for relative, executable in files.items():
			target = os.path.join(directory, relative)
			os.makedirs(os.path.dirname(target), exist_ok=True)
			with open(target, 'w', encoding='utf-8') as out:
				if relative.endswith('ShalltearConfig.cmake'):
					out.write('set(SHALLTEAR_GIT_COMMIT "0123456789ab")\n')
				else:
					out.write(relative)
			if executable:
				os.chmod(target, 0o755)
		with mock.patch.object(build_sdk, 'SDK_DIR', directory), \
				contextlib.redirect_stdout(io.StringIO()):
			build_sdk.verify_toolchain(bundle_dotnet=False, bundle_linux=False, platform='macos')
			if build_sdk.packaged_commit('macos') != '0123456789ab':
				fail("packaged_commit('macos') should read ShalltearConfig.cmake inside Shalltear.app/Contents/Resources")
			expected_web = os.path.join(directory, 'Shalltear.app', 'Contents', 'Resources', 'Web')
			if build_sdk.web_sdk_root('macos') != expected_web:
				fail("web_sdk_root('macos') should point inside Shalltear.app/Contents/Resources/Web")
			if build_sdk.web_sdk_root('windows') != build_sdk.WEB_SDK_DIR or build_sdk.web_sdk_root('linux') != build_sdk.WEB_SDK_DIR:
				fail("web_sdk_root on Windows/Linux should point to WEB_SDK_DIR")
			expected_android = os.path.join(directory, 'Shalltear.app', 'Contents', 'Resources', 'Android')
			if build_sdk.android_sdk_root('macos') != expected_android:
				fail("android_sdk_root('macos') should point inside Shalltear.app/Contents/Resources/Android")
			expected_pack = os.path.join(directory, 'Shalltear.app', 'Contents', 'Resources', 'Toolchain', 'Android', 'pack')
			if build_sdk.android_pack_root('macos') != expected_pack:
				fail("android_pack_root('macos') should point inside Shalltear.app/Contents/Resources/Toolchain/Android/pack")
		checks += 6

		for rel in (
			f'{app}/Resources/Toolchain/LLVM/bin/clang++',
			f'{app}/Resources/Toolchain/LLVM/bin/ld.lld',
			f'{app}/Resources/Toolchain/LLVM/bin/ld64.lld',
			f'{app}/Resources/Toolchain/LLVM/bin/llvm-strip',
			f'{app}/Resources/Toolchain/LLVM/bin/llvm-symbolizer',
		):
			target = os.path.join(directory, rel)
			os.makedirs(os.path.dirname(target), exist_ok=True)
			with open(target, 'w', encoding='utf-8') as out:
				out.write(rel)
			os.chmod(target, 0o755)
		lic = os.path.join(directory, f'{app}/Resources/Toolchain/LLVM/LICENSE.TXT')
		with open(lic, 'w', encoding='utf-8') as out:
			out.write('license')
		with mock.patch.object(build_sdk, 'SDK_DIR', directory), \
				contextlib.redirect_stdout(io.StringIO()):
			build_sdk.verify_toolchain(bundle_dotnet=False, bundle_linux=False, bundle_android=True, platform='macos')
		checks += 1

		missing_ld64 = os.path.join(directory, f'{app}/Resources/Toolchain/LLVM/bin/ld64.lld')
		saved_ld64 = open(missing_ld64, 'rb').read()
		os.unlink(missing_ld64)
		with mock.patch.object(build_sdk, 'SDK_DIR', directory), \
				contextlib.redirect_stdout(io.StringIO()):
			try:
				build_sdk.verify_toolchain(bundle_dotnet=False, bundle_linux=False, bundle_android=True, platform='macos')
				refused = False
			except SystemExit:
				refused = True
		with open(missing_ld64, 'wb') as out:
			out.write(saved_ld64)
		os.chmod(missing_ld64, 0o755)
		if not refused:
			fail("macOS SDK verification with bundle_android=True must fail when ld64.lld is missing")
		checks += 1

		for missing_rel in (f'{app}/Frameworks/ShalltearCore.dylib', f'{app}/Resources/Shalltear.icns'):
			missing_path = os.path.join(directory, missing_rel)
			saved = open(missing_path, 'rb').read()
			os.unlink(missing_path)
			with mock.patch.object(build_sdk, 'SDK_DIR', directory), \
					contextlib.redirect_stdout(io.StringIO()):
				try:
					build_sdk.verify_toolchain(bundle_dotnet=False, bundle_linux=False, platform='macos')
					refused = False
				except SystemExit:
					refused = True
			with open(missing_path, 'wb') as out:
				out.write(saved)
			if not refused:
				fail("macOS SDK verification must fail when %s is missing" % missing_rel)
			checks += 1
	finally:
		shutil.rmtree(directory, True)
	return checks


def main():
	if '--list-unclassified' in sys.argv:
		return list_unclassified()

	failures = []

	def fail(message):
		failures.append(message)

	total = check_rules(fail)
	total += check_linux_llvm_rules(fail)
	total += check_macos_llvm_rules(fail)
	total += check_csharp_rules(fail)
	total += check_libclang_rules(fail)
	total += check_archive_pruning(fail)
	total += check_macos_bundle_verification(fail)
	total += check_android_rules(fail)
	total += check_web_rules(fail)
	total += check_ios_rules(fail)
	total += check_real_pack(fail)
	if os.path.isdir(PREBUILT):
		total += check_real_tree(fail)
	else:
		print("SKIPPED: the whole-tree checks need External/Prebuilt/llvm-mingw")

	if failures:
		for message in failures:
			print("FAIL  " + message)
		print("\n%d of %d checks failed" % (len(failures), total))
		return 1
	print("OK - %d checks passed" % total)
	return 0


if __name__ == "__main__":
	sys.exit(main())
