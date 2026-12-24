#include "TestsPCH.h"

#include "TestPlatform.h"
#include "Web/WebPage.h"
#include "Web/WebToolchain.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr std::string_view Template =
		"<title>{{SHALLTEAR_TITLE}}</title>\n{{SHALLTEAR_HEAD}}\n<div><canvas id=\"canvas\"></canvas></div>\n<div id=\"shalltear-progress\"></div>\n"
		"<div id=\"shalltear-error\"></div>\n<div id=\"shalltear-not-supported\"></div>\n<div id=\"shalltear-ended\"></div>\n{{SHALLTEAR_BOOT}}\n";

	class WebPageTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			_root = fs::temp_directory_path() / ("shalltear_webpage_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
												 std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
		}

		void TearDown() override {
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		void Write(const fs::path& path, std::string_view bytes) const {
			fs::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary) << bytes;
		}

		void StageBuild(const fs::path& folder, std::string_view module) const {
			Write(folder / "Game.js", "var ShalltearModule;");
			Write(folder / "Game.wasm", module);
			Write(folder / "ShalltearLoader.js", "loader");
			Write(folder / "Content.Desktop.slpak", "desktop");
			Write(folder / "Content.Mobile.slpak", "mobile");
		}

		static str NodeProgram() {
			const WebToolchain::Discovery tools = WebToolchain::DiscoverInCheckout();
			const WebToolchain::Found* node = tools.Get(WebToolchain::Tool::Node);
			return node && node->status == WebToolchain::Status::Found ? node->folder + "/" + WebToolchain::GetProgram(WebToolchain::Tool::Node) : str();
		}

		static WebPage::PageValues Values(std::string_view id) {
			WebPage::PageValues values;
			values.title = "Game";
			values.buildFolder = "Build/" + str(id);
			values.moduleName = "Game";
			values.families = "Desktop Mobile";
			return values;
		}
	};

} // anonymous namespace

TEST_F(WebPageTest, MarksAreFilled) {
	WebPage::PageValues values = Values("0123456789abcdef");
	values.title = "Coins & <Gems>";
	values.moduleName = "Coin Game";
	values.floor = "Chrome or Edge 137, Firefox 153 or Safari 27";
	values.icons = true;
	values.downloads.push_back({"Coin Game.wasm", 9, 0x0123456789abcdefull});
	values.downloads.push_back({"Content.Desktop.slpak", 7, 0xfull});
	str page;
	str error;
	ASSERT_TRUE(WebPage::Fill(Template, values, page, error)) << error;
	EXPECT_NE(page.find("<title>Coins &amp; &lt;Gems&gt;</title>"), str::npos) << page;
	EXPECT_NE(page.find("<link rel=\"manifest\" href=\"manifest.webmanifest\">"), str::npos) << page;
	EXPECT_NE(page.find("<script src=\"Build/0123456789abcdef/ShalltearLoader.js\" data-module=\"Coin%20Game\" data-families=\"Desktop Mobile\" "
						"data-isolation=\"1\" data-floor=\"Chrome or Edge 137, Firefox 153 or Safari 27\" data-caching=\"1\" "
						"data-files=\"Coin%20Game.wasm:9:0123456789abcdef Content.Desktop.slpak:7:000000000000000f\"></script>"),
			  str::npos)
		<< page;
	EXPECT_EQ(page.find("{{SHALLTEAR_"), str::npos) << page;

	values.isolationWorker = false;
	values.dataCaching = false;
	values.icons = false;
	values.fixedAspect = {16, 9};
	ASSERT_TRUE(WebPage::Fill(Template, values, page, error)) << error;
	EXPECT_NE(page.find("data-isolation=\"0\""), str::npos) << page;
	EXPECT_NE(page.find("data-caching=\"0\""), str::npos) << page;
	EXPECT_NE(page.find("aspect-ratio: 16 / 9"), str::npos) << page;
	EXPECT_EQ(page.find("manifest.webmanifest"), str::npos) << page;

	EXPECT_FALSE(WebPage::Fill("<title>{{SHALLTEAR_TITLE}}</title>{{SHALLTEAR_HEAD}}", values, page, error));
	EXPECT_EQ(error, "the page template has no {{SHALLTEAR_BOOT}} mark");
}

TEST_F(WebPageTest, TemplateWithoutCanvasFailsByName) {
	str error;
	EXPECT_TRUE(WebPage::CheckTemplate(Template, "Default", error)) << error;
	str page(Template);
	page.replace(page.find("id=\"canvas\""), 11, "id=\"view\"");
	EXPECT_FALSE(WebPage::CheckTemplate(page, "Assets/Page.html", error));
	EXPECT_EQ(error, "page template 'Assets/Page.html' has no element with id 'canvas'.");
	page = str(Template);
	page.replace(page.find("{{SHALLTEAR_BOOT}}"), 18, "");
	EXPECT_FALSE(WebPage::CheckTemplate(page, "Assets/Page.html", error));
	EXPECT_EQ(error, "page template 'Assets/Page.html' has no {{SHALLTEAR_BOOT}}.");
}

TEST_F(WebPageTest, BuildFolderNameIsItsFilesHash) {
	StageBuild(_root / "a", "module");
	StageBuild(_root / "b", "module");
	StageBuild(_root / "c", "modulE");
	str a;
	str b;
	str c;
	Vector<WebPage::BuildFile> aFiles{GetMemoryResource(MemTag::Editor)};
	Vector<WebPage::BuildFile> bFiles{GetMemoryResource(MemTag::Editor)};
	Vector<WebPage::BuildFile> cFiles{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(WebPage::HashFolder((_root / "a").generic_string(), a, aFiles, error)) << error;
	ASSERT_TRUE(WebPage::HashFolder((_root / "b").generic_string(), b, bFiles, error)) << error;
	ASSERT_TRUE(WebPage::HashFolder((_root / "c").generic_string(), c, cFiles, error)) << error;
	EXPECT_EQ(a.size(), 16u);
	EXPECT_EQ(a, b);
	EXPECT_NE(a, c);
	ASSERT_EQ(aFiles.size(), 5u);
	EXPECT_EQ(aFiles[0].name, "Content.Desktop.slpak");
	EXPECT_EQ(aFiles[0].size, 7u);
	EXPECT_EQ(aFiles[0].hash, 0xe177654e8aeb6b13ull);
	EXPECT_EQ(aFiles[3].name, "Game.wasm");
	EXPECT_EQ(aFiles[3].size, 6u);
	EXPECT_EQ(aFiles[3].hash, 0x43e6a23362b6daddull);
	ASSERT_EQ(cFiles.size(), 5u);
	EXPECT_EQ(cFiles[3].hash, 0x43e6823362b6a47dull);
	for (size_t at : {0u, 1u, 2u, 4u}) {
		EXPECT_EQ(cFiles[at].name, aFiles[at].name);
		EXPECT_EQ(cFiles[at].hash, aFiles[at].hash) << aFiles[at].name;
	}
	fs::rename(_root / "b" / "Content.Mobile.slpak", _root / "b" / "Content.Mobilf.slpak");
	ASSERT_TRUE(WebPage::HashFolder((_root / "b").generic_string(), b, bFiles, error)) << error;
	EXPECT_NE(a, b);
}

TEST_F(WebPageTest, OlderBuildIsKept) {
	const fs::path builds = _root / "Build";
	str first;
	str second;
	Vector<WebPage::BuildFile> files{GetMemoryResource(MemTag::Editor)};
	u32 older = 0;
	str error;
	StageBuild(builds / ".staging", "first");
	ASSERT_TRUE(WebPage::PlaceBuild(builds.generic_string(), (builds / ".staging").generic_string(), first, files, older, error)) << error;
	EXPECT_EQ(older, 0u);
	StageBuild(builds / ".staging", "second");
	ASSERT_TRUE(WebPage::PlaceBuild(builds.generic_string(), (builds / ".staging").generic_string(), second, files, older, error)) << error;
	EXPECT_NE(first, second);
	EXPECT_EQ(older, 1u);
	EXPECT_TRUE(fs::is_regular_file(builds / first / "Game.wasm"));
	EXPECT_TRUE(fs::is_regular_file(builds / second / "Game.wasm"));
	EXPECT_FALSE(fs::exists(builds / ".staging"));
	ASSERT_EQ(files.size(), 5u);
	EXPECT_EQ(files[3].name, "Game.wasm");
	EXPECT_EQ(files[3].size, 6u);

	StageBuild(builds / ".staging", "second");
	str again;
	Vector<WebPage::BuildFile> againFiles{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(WebPage::PlaceBuild(builds.generic_string(), (builds / ".staging").generic_string(), again, againFiles, older, error)) << error;
	EXPECT_EQ(again, second);
	EXPECT_EQ(older, 1u);
	EXPECT_FALSE(fs::exists(builds / ".staging"));
	ASSERT_EQ(againFiles.size(), 5u);
	EXPECT_EQ(againFiles[3].hash, files[3].hash);

	StageBuild(builds / ".staging", "third");
	str third;
	Vector<WebPage::BuildFile> thirdFiles{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(WebPage::PlaceBuild(builds.generic_string(), (builds / ".staging").generic_string(), third, thirdFiles, older, error, false))
		<< error;
	EXPECT_NE(third, first);
	EXPECT_NE(third, second);
	EXPECT_EQ(older, 0u);
	EXPECT_FALSE(fs::exists(builds / first));
	EXPECT_FALSE(fs::exists(builds / second));
	EXPECT_TRUE(fs::is_regular_file(builds / third / "Game.wasm"));
}

TEST_F(WebPageTest, TemplateFolderCopiesCompanionAssetsAndProtectsOutputs) {
	const fs::path tpl = _root / "Template";
	const fs::path out = _root / "Out";
	Write(tpl / "index.html", "template-index");
	Write(tpl / "style.css", "body { color: white; }");
	Write(tpl / "style.css.meta", "meta-ignored");
	Write(tpl / "img" / "logo.png", "png-bytes");
	Write(tpl / "_headers", "rogue-headers");
	Write(tpl / "Build" / "evil.txt", "rogue-build");
	Write(out / "index.html", "rendered-index");
	Write(out / "_headers", "engine-headers");

	str error;
	ASSERT_TRUE(WebPage::StageTemplateAssets(tpl.generic_string(), out.generic_string(), error)) << error;
	EXPECT_TRUE(fs::is_regular_file(out / "style.css"));
	EXPECT_TRUE(fs::is_regular_file(out / "img" / "logo.png"));
	EXPECT_FALSE(fs::exists(out / "style.css.meta"));
	EXPECT_FALSE(fs::exists(out / "Build" / "evil.txt"));

	std::ifstream indexFile(out / "index.html", std::ios::binary);
	EXPECT_EQ(std::string((std::istreambuf_iterator<char>(indexFile)), std::istreambuf_iterator<char>()), "rendered-index");
	std::ifstream headersFile(out / "_headers", std::ios::binary);
	EXPECT_EQ(std::string((std::istreambuf_iterator<char>(headersFile)), std::istreambuf_iterator<char>()), "engine-headers");

	// output inside template folder must be refused to avoid recursion
	EXPECT_FALSE(WebPage::StageTemplateAssets(tpl.generic_string(), (tpl / "NestedOut").generic_string(), error));
}

TEST_F(WebPageTest, HeadersFileListsBothHeaders) {
	const str headers = WebPage::HeadersFile();
	EXPECT_NE(headers.find("/*\n  Cross-Origin-Opener-Policy: same-origin\n  Cross-Origin-Embedder-Policy: require-corp\n"), str::npos) << headers;
	EXPECT_NE(headers.find("/Build/*\n  Cache-Control: public, max-age=31536000, immutable\n"), str::npos) << headers;
	const str manifest = WebPage::Manifest("Coins \"Two\"", true);
	EXPECT_NE(manifest.find("\"name\": \"Coins \\\"Two\\\"\""), str::npos) << manifest;
	EXPECT_NE(manifest.find("icon-512.png"), str::npos) << manifest;
	EXPECT_EQ(WebPage::Manifest("Coins", false).find("icons"), str::npos);
}

TEST_F(WebPageTest, IncludeCommentsAreDropped) {
	const str script = "var Module;\r\n// include: C:/Engine/Source/Page.js\r\nshow();\n// end include: C:/Engine/Source/Page.js\nrun();\n// include: x";
	EXPECT_EQ(WebPage::WithoutIncludeComments(script), "var Module;\r\nshow();\nrun();\n");
}

TEST_F(WebPageTest, NoToolPathInTheOutput) {
	const str id = "0123456789abcdef";
	const fs::path build = _root / "out" / "Build" / id;
	StageBuild(build, str("\0asm\1\0\0\0", 8));
	const str machine = (_root / "project").generic_string();
	const str paths[] = {machine};
	Vector<str> problems{GetMemoryResource(MemTag::Editor)};
	WebPage::CheckArtifact((_root / "out").generic_string(), Values(id), paths, problems);
	EXPECT_TRUE(problems.empty()) << (problems.empty() ? str() : problems[0]);

	const auto leb = [](size_t value) {
		str out;
		do {
			const u8 low = static_cast<u8>(value & 0x7F);
			value >>= 7;
			out += static_cast<char>(value != 0 ? low | 0x80 : low);
		} while (value != 0);
		return out;
	};
	str debugSection("\0asm\1\0\0\0", 8);
	const str name = ".debug_line";
	const str payload = leb(name.size()) + name + machine;
	debugSection += str(1, '\0') + leb(payload.size()) + payload;
	Write(build / "Game.wasm", debugSection);
	WebPage::CheckArtifact((_root / "out").generic_string(), Values(id), paths, problems);
	EXPECT_TRUE(problems.empty()) << (problems.empty() ? str() : problems[0]);

	Write(build / "Game.js", "var ShalltearModule; // " + machine + "/Source/Game.cpp");
	Write(_root / "out" / "emcc.py", "tool");
	Write(build / "Game.debug.wasm", "dwarf");
	fs::remove(build / "Content.Mobile.slpak");
	WebPage::CheckArtifact((_root / "out").generic_string(), Values(id), paths, problems);
	ASSERT_EQ(problems.size(), 4u);
	str joined;
	for (const str& problem : problems) {
		joined += problem + "\n";
	}
	EXPECT_NE(joined.find("'Build/" + id + "/Game.js' has a path of the build machine (" + machine + ")"), str::npos) << joined;
	EXPECT_NE(joined.find("'emcc.py' is a tool's file"), str::npos) << joined;
	EXPECT_NE(joined.find("'Build/" + id + "/Game.debug.wasm' is a debug file"), str::npos) << joined;
	EXPECT_NE(joined.find("'Build/" + id + "/Content.Mobile.slpak' is missing (loaded by the page)"), str::npos) << joined;
}

TEST_F(WebPageTest, CompressedCopiesAreWrittenWhenAsked) {
	const str node = NodeProgram();
	if (node.empty()) {
		GTEST_SKIP() << "no Node.js in the Web tools";
	}
	const fs::path build = _root / "Build" / "0123456789abcdef";
	StageBuild(build, std::string(20000, 'w'));
	const str files[] = {(build / "Game.wasm").generic_string(), (build / "Game.js").generic_string()};
	str error;
	ASSERT_TRUE(WebPage::WriteCompressedCopies(node, (_root / "scratch").generic_string(), files, error)) << error;
	for (const char* name : {"Game.wasm.br", "Game.wasm.gz", "Game.js.br", "Game.js.gz"}) {
		EXPECT_TRUE(fs::is_regular_file(build / name)) << name;
	}
	EXPECT_LT(fs::file_size(build / "Game.wasm.br"), fs::file_size(build / "Game.wasm"));
	EXPECT_FALSE(fs::exists(build / "Content.Desktop.slpak.br"));
}

TEST_F(WebPageTest, CopiesDecompressToTheOriginal) {
	const str node = NodeProgram();
	if (node.empty()) {
		GTEST_SKIP() << "no Node.js in the Web tools";
	}
	str module;
	for (int index = 0; index < 4000; ++index) {
		module += std::to_string(index * 7919 % 1000) + ",";
	}
	const fs::path build = _root / "Build" / "fedcba9876543210";
	StageBuild(build, module);
	const str files[] = {(build / "Game.wasm").generic_string()};
	str error;
	ASSERT_TRUE(WebPage::WriteCompressedCopies(node, (_root / "scratch").generic_string(), files, error)) << error;
	const fs::path check = _root / "check.js";
	Write(check, "const zlib = require(\"zlib\");\nconst fs = require(\"fs\");\nconst file = process.argv[2];\n"
				 "fs.writeFileSync(file + \".from-br\", zlib.brotliDecompressSync(fs.readFileSync(file + \".br\")));\n"
				 "fs.writeFileSync(file + \".from-gz\", zlib.gunzipSync(fs.readFileSync(file + \".gz\")));\n");
	int exitCode = -1;
	TestPlatform::RunCommand("\"" + node + "\" \"" + check.generic_string() + "\" \"" + (build / "Game.wasm").generic_string() + "\"", exitCode);
	ASSERT_EQ(exitCode, 0);
	for (const char* suffix : {".from-br", ".from-gz"}) {
		std::ifstream stream(build / ("Game.wasm" + std::string(suffix)), std::ios::binary);
		const std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		EXPECT_EQ(bytes, module) << suffix;
	}
}
