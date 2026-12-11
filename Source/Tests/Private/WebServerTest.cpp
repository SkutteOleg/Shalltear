#include "TestsPCH.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "DeviceLossHarness.h"
#include "Platform/EditorPlatform.h"
#include "TestPlatform.h"
#include "Web/WebRun.h"
#include "Web/WebServer.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	void Write(const fs::path& path, std::string_view bytes) {
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << bytes;
	}

	std::string Read(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	class WebServerTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			if (!TestPlatform::RunsEditor()) {
				GTEST_SKIP() << "no editor server on this platform";
			}
			int exitCode = -1;
			TestPlatform::RunCommand("curl --version", exitCode);
			if (exitCode != 0) {
				GTEST_SKIP() << "curl isn't on this machine";
			}
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_webserver_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			Write(_root / "site" / "index.html", "<p>hello</p>");
			Write(_root / "site" / "digits.bin", "0123456789");
			Write(_root / "site" / "Game.wasm", std::string("\0asm\1\0\0\0", 8));
			Write(_root / "site" / "sub" / "inner.txt", "inner");
			Write(_root / "secret.txt", "secret");
		}

		void TearDown() override {
			WebRun::Shutdown();
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		str Site() const { return (_root / "site").generic_string(); }

		std::string Discard() const { return "\"" + (_root / "discard.bin").generic_string() + "\""; }

		static std::string Curl(const std::string& arguments) {
			int exitCode = -1;
			return TestPlatform::RunCommand("curl -sS " + arguments, exitCode);
		}

		std::string Status(u16 port, std::string_view path) const {
			return Curl(std::format("--path-as-is -o {} -w \"%{{http_code}}\" \"http://127.0.0.1:{}{}\"", Discard(), port, path));
		}
	};

	class WebRunTest : public WebServerTest {
	protected:
		fs::path StandInBrowser() const {
			const fs::path browser = _root / ("browser" SLT_TEST_EXE_SUFFIX);
			std::error_code ec;
			fs::copy_file(fs::path(FileSystem::GetExecutablePath().ToString()).parent_path() / ("ShalltearToolStandIn" SLT_TEST_EXE_SUFFIX), browser, ec);
			return ec ? fs::path() : browser;
		}
	};

} // anonymous namespace

TEST_F(WebServerTest, ServesAFileWithBothHeaders) {
	WebServer server;
	str error;
	ASSERT_TRUE(server.Start({Site()}, error)) << error;
	const fs::path body = _root / "body.html";
	const std::string headers = Curl(std::format("-D - -o \"{}\" http://127.0.0.1:{}/index.html", body.generic_string(), server.GetPort()));
	EXPECT_NE(headers.find("HTTP/1.1 200 OK"), std::string::npos) << headers;
	for (const char* header : {"Cross-Origin-Opener-Policy: same-origin", "Cross-Origin-Embedder-Policy: require-corp",
							   "Cross-Origin-Resource-Policy: same-origin", "Cache-Control: no-store", "Content-Type: text/html"}) {
		EXPECT_NE(headers.find(header), std::string::npos) << header << "\n"
														   << headers;
	}
	EXPECT_EQ(headers.find("charset"), std::string::npos) << headers;
	EXPECT_EQ(Read(body), "<p>hello</p>");
	EXPECT_EQ(server.GetAddress(), std::format("http://localhost:{}", server.GetPort()));
}

TEST_F(WebServerTest, RangeReturnsThePart) {
	WebServer server;
	str error;
	ASSERT_TRUE(server.Start({Site()}, error)) << error;
	const fs::path body = _root / "part.bin";
	const std::string headers = Curl(std::format("-r 2-5 -D - -o \"{}\" http://127.0.0.1:{}/digits.bin", body.generic_string(), server.GetPort()));
	EXPECT_NE(headers.find("HTTP/1.1 206 Partial Content"), std::string::npos) << headers;
	EXPECT_NE(headers.find("Content-Range: bytes 2-5/10"), std::string::npos) << headers;
	EXPECT_EQ(Read(body), "2345");
	Curl(std::format("-r 8- -o \"{}\" http://127.0.0.1:{}/digits.bin", body.generic_string(), server.GetPort()));
	EXPECT_EQ(Read(body), "89");
	const std::string refused = Curl(std::format("-r 20-30 -D - -o {} http://127.0.0.1:{}/digits.bin", Discard(), server.GetPort()));
	EXPECT_NE(refused.find("416 Range Not Satisfiable"), std::string::npos) << refused;
	EXPECT_NE(refused.find("Content-Range: bytes */10"), std::string::npos) << refused;
}

TEST_F(WebServerTest, PathOutsideTheFolderIs404) {
	WebServer server;
	str error;
	ASSERT_TRUE(server.Start({Site()}, error)) << error;
	for (const char* path : {"/../secret.txt", "/%2e%2e/secret.txt", "/sub/../../secret.txt", "/sub/", "/sub", "/missing.js", "/%00index.html"}) {
		EXPECT_EQ(Status(server.GetPort(), path), "404") << path;
	}
	EXPECT_EQ(Status(server.GetPort(), "/sub/inner.txt"), "200");
	EXPECT_EQ(Status(server.GetPort(), "/index.html?log=1"), "200");
}

TEST_F(WebServerTest, WasmHasItsContentType) {
	WebServer server;
	str error;
	ASSERT_TRUE(server.Start({Site()}, error)) << error;
	const std::string headers = Curl(std::format("-I http://127.0.0.1:{}/Game.wasm", server.GetPort()));
	EXPECT_NE(headers.find("Content-Type: application/wasm"), std::string::npos) << headers;
	EXPECT_NE(headers.find("Content-Length: 8"), std::string::npos) << headers;
	EXPECT_EQ(WebServer::ContentTypeOf("Build/0123/Content.Desktop.slpak"), "application/octet-stream");
	EXPECT_EQ(WebServer::ContentTypeOf("manifest.webmanifest"), "application/manifest+json");
	EXPECT_EQ(WebServer::ContentTypeOf("Build/0123/ShalltearLoader.js"), "text/javascript");
}

TEST_F(WebServerTest, LogLinesReachTheSink) {
	WebServer server;
	str error;
	ASSERT_TRUE(server.Start({Site()}, error)) << error;
	Write(_root / "lines.txt", "info hello\nwarn [Game] careful @Source/Game.cpp:12\nerror broken\nplain line\n");
	EXPECT_EQ(Curl(std::format("-o {} -w \"%{{http_code}}\" --data-binary \"@{}\" http://127.0.0.1:{}/log", Discard(),
							   (_root / "lines.txt").generic_string(), server.GetPort())),
			  "204");
	Vector<WebLogLine> lines;
	server.TakeLines(lines);
	ASSERT_EQ(lines.size(), 4u);
	EXPECT_EQ(lines[0].level, LogLevel::Info);
	EXPECT_EQ(lines[0].text, "hello");
	EXPECT_EQ(lines[1].level, LogLevel::Warn);
	EXPECT_EQ(lines[1].category, "Game");
	EXPECT_EQ(lines[1].text, "careful");
	EXPECT_EQ(lines[1].file, "Source/Game.cpp");
	EXPECT_EQ(lines[1].line, 12u);
	EXPECT_EQ(lines[2].level, LogLevel::Error);
	EXPECT_EQ(lines[3].level, LogLevel::Info);
	EXPECT_EQ(lines[3].text, "plain line");

	EXPECT_FALSE(server.TakeExitCode().has_value());
	Curl(std::format("-o {} --data-binary 3 http://127.0.0.1:{}/exit", Discard(), server.GetPort()));
	EXPECT_EQ(server.TakeExitCode(), std::optional<i32>(3));
}

TEST_F(WebServerTest, StopJoinsWhileAClientIsConnected) {
	WebServer server;
	str error;
	ASSERT_TRUE(server.Start({Site()}, error)) << error;
	const u16 port = server.GetPort();
	std::thread client([port]() {
		str reply;
		EditorPlatform::ProbeLocalPort(port, "GET /index.html HTTP/1.1\r\n", reply, 6000);
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	const auto before = std::chrono::steady_clock::now();
	server.Stop();
	const auto took = std::chrono::steady_clock::now() - before;
	client.join();
	EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(took).count(), 2000);
	EXPECT_FALSE(server.IsRunning());
	str reply;
	EXPECT_FALSE(EditorPlatform::ProbeLocalPort(port, {}, reply, 200));
}

TEST_F(WebServerTest, TwoServersTakeTwoPorts) {
	WebServer first;
	WebServer second;
	str error;
	ASSERT_TRUE(first.Start({Site()}, error)) << error;
	ASSERT_TRUE(second.Start({Site()}, error)) << error;
	EXPECT_NE(first.GetPort(), second.GetPort());
	EXPECT_EQ(Status(first.GetPort(), "/index.html"), "200");
	EXPECT_EQ(Status(second.GetPort(), "/index.html"), "200");
}

TEST_F(WebRunTest, RunnerReportsTheAddress) {
	const fs::path browser = StandInBrowser();
	ASSERT_FALSE(browser.empty());
	const fs::path receipt = _root / "receipt.txt";
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", receipt.generic_string());
	DeviceLossTest::ScopedLog log;
	WebRun::Options options;
	options.folder = Site();
	options.browser = browser.generic_string();
	options.device = str(WebRun::ThisComputer);
	str error;
	ASSERT_TRUE(WebRun::Start(options, error)) << error;
	const u16 port = WebRun::GetPort();
	const str address = WebRun::PageAddress(port);
	EXPECT_EQ(address, std::format("http://localhost:{}/index.html?log=1", port));
	for (int attempt = 0; attempt < 200 && Read(receipt).find("END") == std::string::npos; ++attempt) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", "");
	EXPECT_NE(Read(receipt).find("RUN " + address), std::string::npos) << Read(receipt);
	EXPECT_NE(log.Delivered().Joined().find("Web player at " + address), str::npos) << log.Delivered().Joined();
	EXPECT_TRUE(WebRun::IsRunning());
	WebRun::Stop();
	EXPECT_FALSE(WebRun::IsRunning());
	str reply;
	EXPECT_FALSE(EditorPlatform::ProbeLocalPort(port, {}, reply, 200));
}

TEST_F(WebRunTest, EndedRecordEndsTheRun) {
	const fs::path browser = StandInBrowser();
	ASSERT_FALSE(browser.empty());
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", (_root / "receipt.txt").generic_string());
	DeviceLossTest::ScopedLog log;
	WebRun::Options options;
	options.folder = Site();
	options.browser = browser.generic_string();
	str error;
	ASSERT_TRUE(WebRun::Start(options, error)) << error;
	const u16 port = WebRun::GetPort();
	Write(_root / "lines.txt", "info [Game] started\n");
	Curl(std::format("-o {} --data-binary \"@{}\" http://127.0.0.1:{}/log", Discard(), (_root / "lines.txt").generic_string(), port));
	Curl(std::format("-o {} --data-binary 0 http://127.0.0.1:{}/exit", Discard(), port));
	WebRun::PumpEditor();
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", "");
	EXPECT_FALSE(WebRun::IsRunning());
	EXPECT_NE(log.Delivered().Joined().find("the game in the browser exited with code 0"), str::npos) << log.Delivered().Joined();
	str reply;
	EXPECT_FALSE(EditorPlatform::ProbeLocalPort(port, {}, reply, 200));
}

TEST_F(WebRunTest, BatchRunReturnsThePagesExitCode) {
	const fs::path browser = StandInBrowser();
	ASSERT_FALSE(browser.empty());
	const fs::path receipt = _root / "receipt.txt";
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", receipt.generic_string());
	DeviceLossTest::ScopedLog log;
	WebRun::Options options;
	options.folder = Site();
	options.browser = browser.generic_string();
	options.arguments = "--frames 30";
	std::atomic<int> code{-1};
	std::thread run([&]() { code = WebRun::RunToEnd(options, 2); });
	std::string opened;
	for (int attempt = 0; attempt < 500 && (opened = Read(receipt)).find("END") == std::string::npos; ++attempt) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	const size_t at = opened.find("http://localhost:");
	const u16 port = at == std::string::npos ? 0 : static_cast<u16>(std::stoi(opened.substr(at + 17)));
	if (port != 0) {
		EXPECT_EQ(Status(port, "/index.html"), "200");
		std::this_thread::sleep_for(std::chrono::milliseconds(2500));
		Write(_root / "lines.txt", "warn [Game] careful\n");
		Curl(std::format("-o {} --data-binary \"@{}\" http://127.0.0.1:{}/log", Discard(), (_root / "lines.txt").generic_string(), port));
		Curl(std::format("-o {} --data-binary 3 http://127.0.0.1:{}/exit", Discard(), port));
	}
	run.join();
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", "");
	EXPECT_NE(opened.find(std::format("RUN http://localhost:{}/index.html?log=1&args=--frames+30", port)), std::string::npos) << opened;
	EXPECT_EQ(code.load(), 3);
	const str delivered = log.Delivered().Joined();
	EXPECT_NE(delivered.find("careful"), str::npos) << delivered;
	EXPECT_NE(delivered.find("the game in the browser exited with code 3"), str::npos) << delivered;
	EXPECT_FALSE(WebRun::IsRunning());
	str reply;
	EXPECT_FALSE(EditorPlatform::ProbeLocalPort(port, {}, reply, 200));
}

TEST_F(WebRunTest, UnloadedPageFailsTheBatchRun) {
	const fs::path browser = StandInBrowser();
	ASSERT_FALSE(browser.empty());
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", (_root / "receipt.txt").generic_string());
	DeviceLossTest::ScopedLog log;
	WebRun::Options options;
	options.folder = Site();
	options.browser = browser.generic_string();
	EXPECT_EQ(WebRun::RunToEnd(options, 1), 1);
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", "");
	EXPECT_NE(log.Delivered().Joined().find("no browser loaded http://localhost:"), str::npos) << log.Delivered().Joined();
	EXPECT_FALSE(WebRun::IsRunning());
}

TEST_F(WebRunTest, BuildBrowserLaunchCommandHandlesMacOSAppBundle) {
	const fs::path bundle = _root / "Custom Browser.app";
	fs::create_directories(bundle / "Contents" / "MacOS");
	const str address = "http://localhost:8080/index.html?log=1";
	const str command = WebRun::BuildBrowserLaunchCommand(bundle.generic_string(), address);
	if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
		EXPECT_NE(command.find(QuoteCommandArgument(EditorPlatform::FindSystemTool("open")) + " -a "), str::npos) << command;
		EXPECT_NE(command.find(QuoteCommandArgument(bundle.generic_string())), str::npos) << command;
	} else {
		EXPECT_EQ(command, QuoteCommandArgument(bundle.generic_string()) + " " + QuoteCommandArgument(address));
	}
	const str plain = WebRun::BuildBrowserLaunchCommand("/path/to/chrome", address);
	EXPECT_EQ(plain, QuoteCommandArgument("/path/to/chrome") + " " + QuoteCommandArgument(address));
}
