#include "Targets/WebTarget.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Reflection/TypeInfo.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "BuildIssueActions.h"
#include "Platform/EditorPlatform.h"
#include "Web/WebPage.h"
#include "Web/WebRun.h"
#include "Web/WebSteps.h"
#include "Web/WebToolchain.h"
#include "Web/WebToolsFlow.h"

#include <charconv>
#include <filesystem>
#include <format>

namespace Shalltear {

	namespace {

		constexpr std::string_view MissingSDKFix = "Run `cmake --preset web-static-release` -> `cmake --build --preset web-static-release`.";

		void AddIssue(Vector<BuildIssue>& out, const str& profile, str message, std::string_view key = {}) {
			out.push_back(BuildIssue{BuildIssueSeverity::Error, profile, str(key), std::move(message)});
		}

		str Setting(const ResolvedProfile& profile, std::string_view key, std::string_view fallback) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting && !setting->value.empty() ? setting->value : str(fallback);
		}

		BuildSettingDesc Desc(const char* key, BuildSettingType type, const char* label, const char* help, const char* defaultValue = "") {
			BuildSettingDesc desc;
			desc.key = key;
			desc.type = type;
			desc.label = label;
			desc.help = help;
			desc.defaultValue = defaultValue;
			return desc;
		}

		bool ReadMemory(const ResolvedProfile& profile, i32& out) {
			const str text = Setting(profile, "maximumMemory", "2048");
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
			return error == std::errc() && end == text.data() + text.size() && out >= WebTarget::MIN_MEMORY_LIMIT &&
				   out <= WebTarget::MAX_MEMORY_LIMIT;
		}

	} // anonymous namespace

	bool WebTarget::IsAvailable(str& outReason) const {
		outReason.clear();
		const std::string_view host = EditorPlatform::GetHostPlatformName();
		if (host != "Windows" && host != "Linux" && host != "MacOS") {
			outReason = "Web builds need a Windows, Linux, or macOS host";
			return false;
		}
		return true;
	}

	bool WebTarget::UsesTextureFamily(const ResolvedProfile& profile, TextureFamily family) const {
		const str families = Setting(profile, "textureFamilies", "DesktopAndMobile");
		return families == "DesktopAndMobile" || families == (family == TextureFamily::Mobile ? "Mobile" : "Desktop");
	}

	void WebTarget::DescribeSettings(Vector<BuildSettingDesc>& out) const {
		BuildSettingDesc families = Desc("textureFamilies", BuildSettingType::Enum, "Texture Families",
										 "BC for desktop GPUs, ASTC for phones (a page downloads only what its GPU reads)", "DesktopAndMobile");
		families.enumValues = {str("DesktopAndMobile"), str("Desktop"), str("Mobile")};
		out.push_back(std::move(families));
		BuildSettingDesc pageTemplate = Desc("pageTemplate", BuildSettingType::Path, "Page Template",
											 "HTML file or folder with index.html (empty = engine's page)");
		pageTemplate.pathExtensions = {str("html"), str("htm")};
		out.push_back(std::move(pageTemplate));
		BuildSettingDesc canvas = Desc("canvasSize", BuildSettingType::Enum, "Canvas Size",
									   "fill the page, or keep the Player resolution's aspect with bars", "FillThePage");
		canvas.enumValues = {str("FillThePage"), str("Fixed")};
		out.push_back(std::move(canvas));
		out.push_back(Desc("maximumMemory", BuildSettingType::Int, "Maximum Memory", "MiB the game's memory may grow to (256-4096)", "2048"));
		out.push_back(Desc("isolationServiceWorker", BuildSettingType::Bool, "Isolation Service Worker",
						   "run from a server without the 2 isolation headers (1 reload)", "true"));
		out.push_back(Desc("dataCaching", BuildSettingType::Bool, "Data Caching", "keep content packages in the browser between visits", "true"));
		out.push_back(Desc("compressedCopies", BuildSettingType::Bool, "Compressed Copies", "write .br/.gz copies for a server serving them",
						   "false"));
		out.push_back(Desc("browser", BuildSettingType::Path, "Browser For Build And Run", "program Build And Run opens (empty = system default)"));
		out.push_back(Desc("copyDebugSymbols", BuildSettingType::Bool, "Copy Debug Symbols",
						   "keep function names + write DWARF for a browser's debugger (a Debug configuration has both either way)", "false"));
		out.push_back(Desc("aotCompile", BuildSettingType::Bool, "Optimize AOT (C#)",
						   "optimize ahead-of-time WebAssembly C# code for speed (-O3) in Release builds (off = faster -O1 builds)", "true"));
		out.push_back(Desc("keepPreviousBuilds", BuildSettingType::Bool, "Keep Previous Builds",
						   "retain older Build/<hash> folders in the output directory", "false"));
	}

	void WebTarget::Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		i32 memory = 0;
		if (!ReadMemory(profile, memory)) {
			AddIssue(out, profile.name, std::format("Maximum Memory should be {}-{} MiB.", MIN_MEMORY_LIMIT, MAX_MEMORY_LIMIT), "maximumMemory");
		}
		if (const str setting = Setting(profile, "pageTemplate", ""); !setting.empty()) {
			str templateName;
			const str page = ReadPageTemplate(projectPath, setting, templateName);
			str templateError;
			if (page.empty()) {
				AddIssue(out, profile.name, std::format("page template '{}' wasn't found.", templateName), "pageTemplate");
			} else if (!WebPage::CheckTemplate(page, templateName, templateError)) {
				AddIssue(out, profile.name, templateError, "pageTemplate");
			}
		}
		if (Setting(profile, "canvasSize", "FillThePage") == "Fixed") {
			const Vec2I resolution = PlayerResolution();
			if (resolution.x <= 0 || resolution.y <= 0) {
				AddIssue(out, profile.name, "Canvas Size Fixed needs the Player settings' Default Screen Width and Height above 0.", "canvasSize");
			}
		}
		const WebToolchain::Discovery tools = WebToolchain::DiscoverTools();
		if (!tools.IsComplete()) {
			if (WebToolchain::IsBatchMode()) {
				AddIssue(out, profile.name, std::format("Web tools were not found ({}). Fix: open the project in the editor -> build for Web once (or run python Scripts/fetch_prebuilt.py --toolchain --web in a checkout).", WebToolchain::DescribeMissing(tools)));
			} else {
				AddIssue(out, profile.name, std::format("Web tools are missing: {}.", WebToolchain::DescribeMissing(tools)));
				out.back().action = str(WebToolchain::FetchToolsAction);
			}
		}
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, Triple);
		if (probe.root.empty()) {
			AddIssue(out, profile.name,
					 "a Shalltear player links the game statically + no STATIC SDK built for Web was found. " + (probe.fix.empty() ? str(MissingSDKFix) : probe.fix));
		}
	}

	void WebTarget::ConfigurePipeline(BuildContext& context) const {
		BuildProfileOps::StaticSDKProbe probe;
		BuildProfileOps::FindStaticSDKRoot(probe, Triple);
		context.sdkRoot = probe.root;
		if (!probe.root.empty()) {
			context.Log("static SDK: " + probe.root + " (" + probe.source + ")");
		}
		context.entrySource = "PlayerMain.cpp";
		context.windowedSubsystem = true;
		context.useEditorCompiler = false;
		context.defaultCompressionMethod = "LZ4HC";
		context.defines.push_back("SLT_PLAYER");
		const WebToolchain::Discovery tools = WebToolchain::DiscoverTools();
		if (tools.IsComplete()) {
			context.configureDefinitions.push_back("SHALLTEAR_WEB_TOOLS=" + tools.root);
			context.Log(std::format("Web tools: {} ({})", tools.root, tools.source));
		}
		i32 memory = 0;
		if (context.profile && ReadMemory(*context.profile, memory)) {
			context.configureDefinitions.push_back(std::format("SHALLTEAR_WEB_MAXIMUM_MEMORY={}", memory));
		}
	}

	str WebTarget::GetLaunchCommand(const BuildContext& context) const {
		const str checkout = WebToolchain::FindCheckout();
		const str python = WebToolchain::FindPython(WebToolchain::DiscoverInCheckout());
		if (checkout.empty() || python.empty() || context.stagingDir.empty()) {
			return {};
		}
		return std::format("{} {} {} --log {}", QuoteCommandArgument(python), QuoteCommandArgument(checkout + "/Scripts/web_run.py"),
						   QuoteCommandArgument(context.stagingDir), QuoteCommandArgument(context.intermediateDir + "/web.log"));
	}

	const IBuildDeviceRunner* WebTarget::GetDeviceRunner() const {
		return &WebRun::GetDeviceRunner();
	}

	void WebTarget::RegisterSteps() {
		WebSteps::Register();
	}

	void WebTarget::RegisterIssueActions() {
		BuildIssueActions::Register(
			WebToolchain::FetchToolsAction, "Fetch Web Tools",
			[](const BuildIssueActions::Request& request) {
				if (request.context) {
					WebToolsFlow::Begin(*request.context);
				}
			},
			nullptr);
	}

	Vec2I WebTarget::PlayerResolution() {
		Vector<SettingsCategoryInfo> categories{GetMemoryResource(MemTag::Editor)};
		Settings::GetCategories(categories);
		for (const SettingsCategoryInfo& category : categories) {
			if (category.path != "Player" || !category.live || !category.type) {
				continue;
			}
			Vec2I resolution;
			for (u32 index = 0; index < category.type->fieldCount; ++index) {
				const FieldInfo& field = category.type->fields[index];
				if (field.addrFn && field.name == StringHash("defaultScreenWidth")) {
					resolution.x = *static_cast<const i32*>(field.addrFn(category.live));
				} else if (field.addrFn && field.name == StringHash("defaultScreenHeight")) {
					resolution.y = *static_cast<const i32*>(field.addrFn(category.live));
				}
			}
			return resolution;
		}
		return {};
	}

	str WebTarget::ReadPageTemplate(const str& projectRoot, const str& setting, str& outName, str* outTemplateDir) {
		if (outTemplateDir) {
			outTemplateDir->clear();
		}
		if (setting.empty()) {
			outName = "Default";
			return FileSystem::ReadTextFile(Path(str(WebPage::TemplateFolder) + "/index.html"), MemTag::Editor);
		}
		outName = setting;
		const std::filesystem::path path(setting);
		const std::filesystem::path full = path.is_absolute() ? path : std::filesystem::path(projectRoot) / path;
		std::error_code ec;
		if (std::filesystem::is_directory(full, ec)) {
			const std::filesystem::path indexFile = full / "index.html";
			if (outTemplateDir) {
				*outTemplateDir = full.generic_string();
			}
			outName = (path / "index.html").generic_string();
			return FileSystem::Exists(Path(indexFile.generic_string())) ? FileSystem::ReadTextFile(Path(indexFile.generic_string()), MemTag::Editor) : str();
		}
		return FileSystem::Exists(Path(full.generic_string())) ? FileSystem::ReadTextFile(Path(full.generic_string()), MemTag::Editor) : str();
	}

} // namespace Shalltear
