#include "Targets/WebTarget.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "Platform/EditorPlatform.h"
#include "Web/WebSteps.h"
#include "Web/WebToolchain.h"

#include <charconv>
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
		if (host != "Windows" && host != "Linux") {
			outReason = "Web builds need a Windows or Linux host";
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
		out.push_back(Desc("pageTemplate", BuildSettingType::Path, "Page Template", "HTML page of the project's (empty = engine's page)"));
		BuildSettingDesc canvas = Desc("canvasSize", BuildSettingType::Enum, "Canvas Size",
									   "fill the page, or keep the Player resolution's aspect with bars", "FillThePage");
		canvas.enumValues = {str("FillThePage"), str("Fixed")};
		out.push_back(std::move(canvas));
		out.push_back(Desc("maximumMemory", BuildSettingType::Int, "Maximum Memory", "MiB the game's memory may grow to (256-4096)", "2048"));
		out.push_back(Desc("isolationServiceWorker", BuildSettingType::Bool, "Isolation Service Worker",
						   "run from a server without the 2 isolation headers (1 reload)", "true"));
		out.push_back(Desc("compressedCopies", BuildSettingType::Bool, "Compressed Copies", "write .br/.gz copies for a server serving them",
						   "false"));
		out.push_back(Desc("browser", BuildSettingType::Path, "Browser For Build And Run", "program Build And Run opens (empty = system default)"));
	}

	void WebTarget::Validate(const str&, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
		i32 memory = 0;
		if (!ReadMemory(profile, memory)) {
			AddIssue(out, profile.name, std::format("Maximum Memory should be {}-{} MiB.", MIN_MEMORY_LIMIT, MAX_MEMORY_LIMIT), "maximumMemory");
		}
		const WebToolchain::Discovery tools = WebToolchain::DiscoverInCheckout();
		if (!tools.IsComplete()) {
			AddIssue(out, profile.name, std::format("Web tools are missing: {}. Run `{}`.", WebToolchain::DescribeMissing(tools), WebToolchain::FetchCommand));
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
		context.defines.push_back("SLT_PLAYER");
		const WebToolchain::Discovery tools = WebToolchain::DiscoverInCheckout();
		if (tools.IsComplete()) {
			context.configureDefinitions.push_back("SHALLTEAR_WEB_TOOLS=" + tools.root);
			context.Log("Web tools: " + tools.root);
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

	void WebTarget::RegisterSteps() {
		WebSteps::Register();
	}

} // namespace Shalltear
