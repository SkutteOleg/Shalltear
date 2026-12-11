#include "TestsPCH.h"

#include "Android/AndroidCrashes.h"
#include "Android/AndroidDevices.h"
#include "Android/AndroidLibraryReader.h"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr std::string_view PlayerId = "1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d";
	constexpr std::string_view LibcId = "6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2";

	constexpr std::string_view AbortDump = R"(*** *** *** *** *** *** *** *** *** *** *** *** *** *** *** ***
Build fingerprint: 'google/sdk_gphone64_x86_64/emu64xa:14/UE1A.230829.036/10883441:userdebug/dev-keys'
Revision: '0'
ABI: 'x86_64'
Timestamp: 2026-11-27 14:02:11.390865236+0000
Process uptime: 3s
Cmdline: com.pocket.game
pid: 4321, tid: 4350, name: GameThread  >>> com.pocket.game <<<
uid: 10190
signal 6 (SIGABRT), code -1 (SI_QUEUE), fault addr --------
Abort message: 'game asked for an abort'
    rax 0000000000000000  rbx 0000000000001071  rcx 00007a3f3d4c1f4e  rdx 0000000000000006
    rip 00007a3f3d4c1f4e  rbp 0000000000000000  rsp 00007a1c2d3e5f80  eflags 0000000000000246

backtrace:
      #00 pc 000000000005c38f  /apex/com.android.runtime/lib64/bionic/libc.so (abort+175) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)
      #01 pc 00000000001a2b3c  /data/app/~~Gq7w==/com.pocket.game-Zx3==/base.apk!libShalltearPlayer.so (offset 0x4000) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
      #02 pc 00000000001a2c10  /data/app/~~Gq7w==/com.pocket.game-Zx3==/base.apk!libShalltearPlayer.so (offset 0x4000) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
      #03 pc 00000000000d1a0a  /apex/com.android.runtime/lib64/bionic/libc.so (__pthread_start(void*)+58) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)
      #04 pc 0000000000067e8c  /apex/com.android.runtime/lib64/bionic/libc.so (__start_thread+60) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)

stack:
         00007a1c2d3e5f80  0000000000000000
)";

	constexpr std::string_view NullDump = R"(*** *** *** *** *** *** *** *** *** *** *** *** *** *** *** ***
pid: 5100, tid: 5133, name: GameThread  >>> com.pocket.game <<<
signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x0000000000000000
Cause: null pointer dereference
backtrace:
      #00 pc 00000000001b0018  /data/app/~~Gq7w==/com.pocket.game-Zx3==/base.apk!libShalltearPlayer.so (offset 0x4000) (Game::Update(float)+24) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
      #01 pc 00000000001a9000  /data/app/~~Gq7w==/com.pocket.game-Zx3==/base.apk!libShalltearPlayer.so (offset 0x4000) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
)";

	constexpr std::string_view OverflowDump = R"(*** *** *** *** *** *** *** *** *** *** *** *** *** *** *** ***
pid: 5200, tid: 5233, name: GameThread  >>> com.pocket.game <<<
signal 11 (SIGSEGV), code 2 (SEGV_ACCERR), fault addr 0x00007a1c2d3e4ff8
Cause: stack pointer is in a non-stack region (stack overflow)
backtrace:
      #00 pc 00000000001c000c  /data/app/~~Gq7w==/com.pocket.game-Zx3==/lib/x86_64/libShalltearPlayer.so (Recurse(int)+12) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
      #01 pc 00000000001c0028  /data/app/~~Gq7w==/com.pocket.game-Zx3==/lib/x86_64/libShalltearPlayer.so (Recurse(int)+40) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
      #02 pc 00000000001c0028  /data/app/~~Gq7w==/com.pocket.game-Zx3==/lib/x86_64/libShalltearPlayer.so (Recurse(int)+40) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
      #03 pc 00000000001c0028  /data/app/~~Gq7w==/com.pocket.game-Zx3==/lib/x86_64/libShalltearPlayer.so (Recurse(int)+40) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
memory map (412 entries):
)";

	constexpr std::string_view NotRespondingReport = R"(Drop box contents: 152 entries
Max entries: 1000
Searching for: data_app_anr

========================================
2026-11-27 21:02:10 data_app_anr (compressed text, 9120 bytes)
Process: com.other.app
PID: 3100
UID: 10090

Subject: Broadcast of Intent { act=android.intent.action.SCREEN_ON }

----- pid 3100 at 2026-11-27 21:02:06.120000000-0800 -----
Cmd line: com.other.app
DALVIK THREADS (1):
"main" prio=5 tid=1 Native
  | sysTid=3100 nice=-10 cgrp=top-app sched=0/0 handle=0x7d72468484f8
  native: #00 pc 000000000005bdc6  /apex/com.android.runtime/lib64/bionic/libc.so (syscall+22) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)

----- end 3100 -----

----- pid 578 at 2026-11-27 21:02:06.924535687-0800 -----
Cmd line: system_server
DALVIK THREADS (174):
"ShalltearGame" prio=5 tid=90 Native
  | sysTid=999 nice=0 cgrp=foreground
  native: #00 pc 000000000005bdc6  /apex/com.android.runtime/lib64/bionic/libc.so (syscall+22) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)

----- end 578 -----

========================================
2026-11-27 21:18:24 data_app_anr (compressed text, 24246 bytes)
Process: com.pocket.game
PID: 4321
UID: 10111
Frozen: false
Package: com.pocket.game v3
Foreground: Yes
Activity: com.pocket.game/dev.shalltear.player.PlayerActivity
Loading-Progress: 1.0
Dropped-Count: 0

CPU usage from 274352ms to 0ms ago (2026-11-27 21:13:45.850 to 2026-11-27 21:18:20.202):
  1.3% 578/system_server: 0.2% user + 1% kernel / faults: 3899 minor 3 major
23% TOTAL: 16% user + 1.9% kernel + 0% iowait + 4.8% irq + 0.1% softirq
Subject: Input dispatching timed out (Application does not have a focused window)

----- pid 4321 at 2026-11-27 21:18:20.549942124-0800 -----
Cmd line: com.pocket.game
ABI: 'x86_64'
DALVIK THREADS (19):
"main" prio=5 tid=1 Native
  | group="main" sCount=1 ucsCount=0 flags=1 obj=0x72ce0f58 self=0x7d7101e25be0
  | sysTid=4321 nice=-10 cgrp=top-app sched=0/0 handle=0x7d72468484f8
  | held mutexes=
  native: #00 pc 000000000005bdc6  /apex/com.android.runtime/lib64/bionic/libc.so (syscall+22) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)
  native: #01 pc 00000000000cc0c2  /apex/com.android.runtime/lib64/bionic/libc.so (pthread_cond_wait+50) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)
  native: #02 pc 00000000006ea981  /data/app/~~FesBm72lVGcsrIheOpVbzw==/com.pocket.game-2jOH9rxel4MtcYl7paLtKw==/base.apk (offset c000) (???) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
  at dev.shalltear.player.PlayerBridge.nativeSurfaceDestroyed(Native method)
  at dev.shalltear.player.PlayerView.surfaceDestroyed(PlayerView.java:93)

"ShalltearGame" prio=10 tid=20 Native
  | group="main" sCount=1 ucsCount=0 flags=1 obj=0x12f81c38 self=0x7d7101e60d80
  | sysTid=4350 nice=-10 cgrp=top-app sched=0/0 handle=0x7d6f78c8fcf0
  | state=R schedstat=( 179243098480 1237932316 3227 ) utm=17803 stm=120 core=1 HZ=100
  | held mutexes=
  native: #00 pc 000000000016fe04  /data/app/~~FesBm72lVGcsrIheOpVbzw==/com.pocket.game-2jOH9rxel4MtcYl7paLtKw==/base.apk (offset c000) (???) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
  native: #01 pc 00000000005387c0  /data/app/~~FesBm72lVGcsrIheOpVbzw==/com.pocket.game-2jOH9rxel4MtcYl7paLtKw==/base.apk (offset c000) (???) (BuildId: 1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d)
  native: #02 pc 00000000000ccd2a  /apex/com.android.runtime/lib64/bionic/libc.so (__pthread_start(void*)+58) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)
  (no managed stack frames)

"ShalltearGame" prio=10 (not attached)
  | sysTid=4351 nice=-10 cgrp=top-app
  native: #00 pc 000000000005bdc6  /apex/com.android.runtime/lib64/bionic/libc.so (syscall+22) (BuildId: 6a0e1c5e2d8a0dd0e2c1d6e5fbd1e1a2)

----- end 4321 -----
)";

	AndroidCrashes::Dump Read(std::string_view text, std::string_view package = "com.pocket.game") {
		AndroidCrashes::DumpReader reader{str(package)};
		u32 ended = 0;
		size_t at = 0;
		while (at < text.size()) {
			const size_t end = std::min(text.find('\n', at), text.size());
			ended += reader.Feed(text.substr(at, end - at)) ? 1 : 0;
			at = end + 1;
		}
		ended += reader.Finish() ? 1 : 0;
		EXPECT_LE(ended, 1u);
		return reader.Take();
	}

	fs::path MakeRoot(const char* label) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / (std::string("shalltear_") + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

} // anonymous namespace

TEST(AndroidCrashesTest, ParsesFrames) {
	const AndroidCrashes::Dump abort = Read(AbortDump);
	EXPECT_EQ(abort.pid, 4321u);
	EXPECT_EQ(abort.tid, 4350u);
	EXPECT_EQ(abort.thread, "GameThread");
	EXPECT_EQ(abort.process, "com.pocket.game");
	EXPECT_EQ(abort.signal, "signal 6 (SIGABRT), code -1 (SI_QUEUE), fault addr --------");
	EXPECT_EQ(abort.abortMessage, "game asked for an abort");
	ASSERT_EQ(abort.frames.size(), 5u);
	EXPECT_EQ(abort.frames[0].index, 0u);
	EXPECT_EQ(abort.frames[0].pc, 0x5c38fu);
	EXPECT_EQ(abort.frames[0].library, "libc.so");
	EXPECT_EQ(abort.frames[0].symbol, "abort+175");
	EXPECT_EQ(abort.frames[0].buildId, LibcId);
	EXPECT_EQ(abort.frames[1].pc, 0x1a2b3cu);
	EXPECT_EQ(abort.frames[1].library, "libShalltearPlayer.so");
	EXPECT_TRUE(abort.frames[1].symbol.empty());
	EXPECT_EQ(abort.frames[1].buildId, PlayerId);
	EXPECT_EQ(abort.frames[3].symbol, "__pthread_start(void*)+58");

	const AndroidCrashes::Dump null = Read(NullDump);
	EXPECT_EQ(null.signal, "signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x0000000000000000");
	ASSERT_EQ(null.frames.size(), 2u);
	EXPECT_EQ(null.frames[0].symbol, "Game::Update(float)+24");
	EXPECT_EQ(null.frames[0].pc, 0x1b0018u);

	const AndroidCrashes::Dump overflow = Read(OverflowDump);
	ASSERT_EQ(overflow.frames.size(), 4u);
	EXPECT_EQ(overflow.frames[3].index, 3u);
	EXPECT_EQ(overflow.frames[3].library, "libShalltearPlayer.so");
	EXPECT_EQ(overflow.frames[3].symbol, "Recurse(int)+40");

	AndroidCrashes::Frame native;
	ASSERT_TRUE(AndroidCrashes::ParseFrame("  native: #00 pc 000000000009ab8c  /apex/com.android.runtime/lib64/bionic/libc.so (syscall+28) (BuildId: 6a0e)", native));
	EXPECT_EQ(native.pc, 0x9ab8cu);
	EXPECT_EQ(native.symbol, "syscall+28");
	EXPECT_EQ(native.buildId, "6a0e");
	EXPECT_FALSE(AndroidCrashes::ParseFrame("    rax 0000000000000000  rbx 0000000000001071", native));
}

TEST(AndroidCrashesTest, AnotherAppsDumpIsSkipped) {
	str other(NullDump);
	other.replace(other.find(">>> com.pocket.game <<<"), 23, ">>> com.other.app <<<");
	EXPECT_TRUE(Read(other).frames.empty());
	EXPECT_EQ(Read(other, "com.other.app").frames.size(), 2u);

	AndroidCrashes::DumpReader reader{"com.pocket.game"};
	u32 ended = 0;
	for (std::string_view text : {std::string_view(OverflowDump), std::string_view(NullDump)}) {
		size_t at = 0;
		while (at < text.size()) {
			const size_t end = std::min(text.find('\n', at), text.size());
			ended += reader.Feed(text.substr(at, end - at)) ? 1 : 0;
			at = end + 1;
		}
	}
	ended += reader.Finish() ? 1 : 0;
	EXPECT_EQ(ended, 2u);
}

TEST(AndroidCrashesTest, ReportShowsTheGameThread) {
	AndroidCrashes::Dump dump;
	ASSERT_TRUE(AndroidCrashes::ReadNotRespondingReport(NotRespondingReport, "com.pocket.game", 4321, dump));
	EXPECT_EQ(dump.pid, 4321u);
	EXPECT_EQ(dump.tid, 4350u);
	EXPECT_EQ(dump.thread, "ShalltearGame");
	EXPECT_EQ(dump.process, "com.pocket.game");
	EXPECT_NE(dump.reason.find("Input dispatching timed out"), str::npos) << dump.reason;
	ASSERT_EQ(dump.frames.size(), 3u);
	EXPECT_EQ(dump.frames[0].library, "base.apk");
	EXPECT_EQ(dump.frames[0].pc, 0x16fe04u);
	EXPECT_EQ(dump.frames[0].buildId, PlayerId);
	EXPECT_EQ(dump.frames[2].library, "libc.so");
}

TEST(AndroidCrashesTest, AnotherProcessesReportIsSkipped) {
	AndroidCrashes::Dump dump;
	EXPECT_FALSE(AndroidCrashes::ReadNotRespondingReport(NotRespondingReport, "com.pocket.game", 4999, dump));
	EXPECT_FALSE(AndroidCrashes::ReadNotRespondingReport(NotRespondingReport, "com.pocket", 0, dump));
	ASSERT_TRUE(AndroidCrashes::ReadNotRespondingReport(NotRespondingReport, "com.other.app", 0, dump));
	EXPECT_EQ(dump.thread, "main");
	EXPECT_EQ(dump.tid, 3100u);
	EXPECT_EQ(dump.frames.size(), 1u);
}

TEST(AndroidCrashesTest, NotRespondingLineNamesThePackage) {
	EXPECT_TRUE(AndroidCrashes::IsNotRespondingLine("ANR in com.pocket.game (com.pocket.game/dev.shalltear.player.PlayerActivity)", "com.pocket.game"));
	EXPECT_TRUE(AndroidCrashes::IsNotRespondingLine("ANR in com.pocket.game", "com.pocket.game"));
	EXPECT_FALSE(AndroidCrashes::IsNotRespondingLine("ANR in com.pocket.gamex", "com.pocket.game"));
	EXPECT_FALSE(AndroidCrashes::IsNotRespondingLine("ANR in com.other.app", "com.pocket.game"));
	EXPECT_FALSE(AndroidCrashes::IsNotRespondingLine("Start proc 4321:com.pocket.game/u0a190", "com.pocket.game"));
}

TEST(AndroidCrashesTest, LogcatLinesReachTheReader) {
	AndroidCrashes::DumpReader reader{"com.pocket.game"};
	bool ended = false;
	size_t at = 0;
	const std::string_view text = NullDump;
	while (at < text.size()) {
		const size_t end = std::min(text.find('\n', at), text.size());
		AndroidDevices::LogLine line;
		ASSERT_TRUE(AndroidDevices::ParseLogLine("11-27 14:02:11.500  5140  5140 F DEBUG   : " + str(text.substr(at, end - at)), line));
		EXPECT_EQ(line.tag, "DEBUG");
		ended = reader.Feed(line.message) || ended;
		at = end + 1;
	}
	ended = reader.Finish() || ended;
	ASSERT_TRUE(ended);
	EXPECT_EQ(reader.Take().frames.size(), 2u);
}

TEST(AndroidCrashesTest, SymbolizerOutputParses) {
	Vector<AndroidCrashes::Resolved> resolved;
	AndroidCrashes::ParseSymbolizerOutput("Game::Update(float)\nC:/Projects/Pocket/Source/Game.cpp:42:7\n\n??\n??:0:0\n\nJNI_OnLoad\n??:0:0\n\n", resolved);
	ASSERT_EQ(resolved.size(), 3u);
	EXPECT_EQ(resolved[0].function, "Game::Update(float)");
	EXPECT_EQ(resolved[0].file, "C:/Projects/Pocket/Source/Game.cpp");
	EXPECT_EQ(resolved[0].line, 42u);
	EXPECT_TRUE(resolved[1].function.empty());
	EXPECT_TRUE(resolved[1].file.empty());
	EXPECT_EQ(resolved[2].function, "JNI_OnLoad");
	EXPECT_TRUE(resolved[2].file.empty());
}

TEST(AndroidCrashesTest, UnknownLibraryStaysRaw) {
	const AndroidCrashes::Dump abort = Read(AbortDump);
	AndroidCrashes::Symbols symbols;
	Vector<AndroidCrashes::Row> rows;
	AndroidCrashes::Describe(abort, symbols, "llvm-symbolizer", rows);
	ASSERT_EQ(rows.size(), abort.frames.size());
	for (size_t index = 0; index < rows.size(); ++index) {
		EXPECT_EQ(rows[index].text, abort.frames[index].raw);
		EXPECT_TRUE(rows[index].file.empty());
	}
}

namespace {

	std::array<u8, 0x400> MinimalLibrary(bool symbolTable) {
		std::array<u8, 0x400> bytes{};
		const u8 header[] = {0x7F, 'E', 'L', 'F', 2, 1, 1};
		std::copy(std::begin(header), std::end(header), bytes.begin());
		auto put = [&bytes](size_t at, u64 value, u32 width) {
			for (u32 index = 0; index < width; ++index) {
				bytes[at + index] = static_cast<u8>(value >> (8 * index));
			}
		};
		put(0x10, 3, 2);
		put(0x12, 0x3E, 2);
		put(0x20, 64, 8);
		put(0x36, 56, 2);
		put(0x38, 1, 2);
		put(64, 4, 4);
		put(64 + 8, 0x200, 8);
		put(64 + 32, 36, 8);
		put(0x200, 4, 4);
		put(0x204, 20, 4);
		put(0x208, 3, 4);
		bytes[0x20C] = 'G';
		bytes[0x20D] = 'N';
		bytes[0x20E] = 'U';
		for (u32 index = 0; index < 20; ++index) {
			bytes[0x210 + index] = static_cast<u8>(0x1A + index);
		}
		if (symbolTable) {
			put(0x28, 0x300, 8);
			put(0x3A, 64, 2);
			put(0x3C, 2, 2);
			put(0x300 + 64 + 4, 2, 4);
		}
		return bytes;
	}

	void WriteLibrary(const fs::path& path, const std::array<u8, 0x400>& bytes) {
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}

} // anonymous namespace

TEST(AndroidCrashesTest, MatchesByBuildId) {
	const fs::path root = MakeRoot("androidcrashes");
	const fs::path library = root / "Library" / "Player" / "Phone" / "symbols" / "x86_64" / "libShalltearPlayer.so";
	const std::array<u8, 0x400> bytes = MinimalLibrary(true);
	WriteLibrary(library, bytes);
	AndroidLibraryReader::Library read;
	str error;
	ASSERT_TRUE(AndroidLibraryReader::Read(bytes, read, error)) << error;
	EXPECT_EQ(read.buildId, "1a1b1c1d1e1f202122232425262728292a2b2c2d");
	EXPECT_TRUE(read.hasSymbolTable);

	AndroidCrashes::Symbols symbols;
	AndroidCrashes::IndexSymbols((root / "Library" / "Player").generic_string(), symbols);
	ASSERT_EQ(symbols.libraries.size(), 1u);
	EXPECT_EQ(symbols.libraries.begin()->first, read.buildId);
	EXPECT_EQ(symbols.libraries.begin()->second, library.generic_string());

	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidCrashesTest, PrefersTheCopyWithSymbols) {
	const fs::path root = MakeRoot("androidcrashes");
	const fs::path profile = root / "Library" / "Player" / "Phone";
	const fs::path staged = profile / "stage" / "libShalltearPlayer.so";
	WriteLibrary(profile / "apk" / "lib" / "x86_64" / "libShalltearPlayer.so", MinimalLibrary(false));
	WriteLibrary(staged, MinimalLibrary(true));
	WriteLibrary(profile / "symbols" / "x86_64" / "libShalltearPlayer.so", MinimalLibrary(true));
	WriteLibrary(profile / "unpacked" / "lib" / "x86_64" / "libShalltearPlayer.so", MinimalLibrary(false));
	AndroidLibraryReader::Library read;
	str error;
	ASSERT_TRUE(AndroidLibraryReader::Read(MinimalLibrary(false), read, error)) << error;
	EXPECT_FALSE(read.hasSymbolTable);

	AndroidCrashes::Symbols symbols;
	AndroidCrashes::IndexSymbols((root / "Library" / "Player").generic_string(), symbols);
	ASSERT_EQ(symbols.libraries.size(), 1u);
	EXPECT_EQ(symbols.libraries.begin()->second, staged.generic_string());

	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidCrashesTest, FindSymbolizerFindsBundledLLVM) {
	const fs::path root = MakeRoot("androidsymbolizer");
	const fs::path sdk = root / "SDK";
	const fs::path symbolizer = sdk / "Toolchain" / "LLVM" / "bin" / ("llvm-symbolizer" SLT_TEST_EXE_SUFFIX);
	fs::create_directories(symbolizer.parent_path());
	std::ofstream(symbolizer) << "tool";
	const fs::path config = sdk / "Lib" / "cmake" / "Shalltear" / "ShalltearConfig.cmake";
	fs::create_directories(config.parent_path());
	std::ofstream(config) << "set(SHALLTEAR_COMPILER_ID \"AppleClang\")\nset(SHALLTEAR_COMPILER_PATH \"\")\n";

	EXPECT_EQ(AndroidCrashes::FindSymbolizer(sdk.generic_string()), symbolizer.generic_string());
	EXPECT_EQ(AndroidCrashes::FindSymbolizer((sdk / "Android" / "arm64-v8a").generic_string()), symbolizer.generic_string());

	std::error_code ec;
	fs::remove_all(root, ec);
}
