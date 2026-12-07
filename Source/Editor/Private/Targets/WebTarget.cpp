#include "Targets/WebTarget.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "Platform/EditorPlatform.h"
#include "Web/WebSteps.h"
#include "Web/WebToolchain.h"

#include <format>

namespace Shalltear {

	namespace {

		constexpr std::string_view MissingSDKFix = "Run `cmake --preset web-static-release` -> `cmake --build --preset web-static-release`.";

		void AddIssue(Vector<BuildIssue>& out, const str& profile, str message) {
			out.push_back(BuildIssue{BuildIssueSeverity::Error, profile, str(), std::move(message)});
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

	void WebTarget::DescribeSettings(Vector<BuildSettingDesc>&) const {}

	void WebTarget::Validate(const str&, const ResolvedProfile& profile, Vector<BuildIssue>& out) const {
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
