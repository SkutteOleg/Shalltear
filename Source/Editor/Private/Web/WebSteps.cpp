#include "Web/WebSteps.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/ProjectOps.h"

#include "CookFamilies.h"
#include "Targets/WebTarget.h"

#include <filesystem>
#include <format>
#include <system_error>

namespace Shalltear::WebSteps {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view TitleMark = "{{SHALLTEAR_TITLE}}";
		constexpr std::string_view HeadMark = "{{SHALLTEAR_HEAD}}";
		constexpr std::string_view BootMark = "{{SHALLTEAR_BOOT}}";

		str EscapeText(std::string_view text) {
			str out;
			for (char c : text) {
				switch (c) {
				case '&':
					out += "&amp;";
					break;
				case '<':
					out += "&lt;";
					break;
				case '>':
					out += "&gt;";
					break;
				case '"':
					out += "&quot;";
					break;
				default:
					out += c;
					break;
				}
			}
			return out;
		}

		str EncodePath(std::string_view text) {
			str out;
			for (char c : text) {
				const unsigned char byte = static_cast<unsigned char>(c);
				const bool plain = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') || byte == '-' ||
								   byte == '.' || byte == '_' || byte == '~';
				out += plain ? str(1, c) : std::format("%{:02X}", byte);
			}
			return out;
		}

		bool Replace(str& page, std::string_view mark, std::string_view value) {
			bool found = false;
			for (size_t at = page.find(mark); at != str::npos; at = page.find(mark, at + value.size())) {
				page.replace(at, mark.size(), value);
				found = true;
			}
			return found;
		}

		BuildStepStatus StageStep(BuildContext& context) {
			std::error_code ec;
			for (std::string_view suffix : {std::string_view(".js"), std::string_view(".wasm")}) {
				if (!fs::is_regular_file(fs::path(context.stagingDir + "/" + context.executableName + str(suffix)), ec)) {
					context.AddIssue(BuildIssueSeverity::Error, "",
									 std::format("the compile wrote no '{}{}' into '{}'", context.executableName, suffix, context.stagingDir));
					return BuildStepStatus::Failed;
				}
			}
			const str page = FileSystem::ReadTextFile(Path(str(TemplateFolder) + "/index.html"), MemTag::Editor);
			const str start = FileSystem::ReadTextFile(Path(str(TemplateFolder) + "/" + str(StartScript)), MemTag::Editor);
			if (page.empty() || start.empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "", str(TemplateFolder) + " wasn't found (is engine:// mounted?)");
				return BuildStepStatus::Failed;
			}
			str productName;
			u64 created = 0;
			ProjectOps::ReadProjectFile(context.projectRoot, productName, created);
			str families;
			for (TextureFamily family : {TextureFamily::Desktop, TextureFamily::Mobile}) {
				const std::string_view name = CookFamilies::NameOf(family);
				if (fs::is_regular_file(fs::path(context.stagingDir + "/Data/" + CookFamilies::PackageName(family, 2)), ec)) {
					families += (families.empty() ? "" : " ") + str(name);
				}
			}
			str filled;
			str error;
			if (!FillPage(page, productName.empty() ? context.executableName : productName, context.executableName, families, filled, error)) {
				context.AddIssue(BuildIssueSeverity::Error, "", error);
				return BuildStepStatus::Failed;
			}
			if (!FileSystem::WriteTextFile(Path(context.stagingDir + "/index.html"), filled) ||
				!FileSystem::WriteTextFile(Path(context.stagingDir + "/" + str(StartScript)), start)) {
				context.AddIssue(BuildIssueSeverity::Error, "", "couldn't write the page into '" + context.stagingDir + "'");
				return BuildStepStatus::Failed;
			}
			context.Log(std::format("page: index.html -> {}.js", context.executableName));
			return BuildStepStatus::Succeeded;
		}

	} // anonymous namespace

	void Register() {
		BuildStepRegistry::Register("web-stage", BuildPhase::Stage, &StageStep, nullptr, WebTarget::Id);
	}

	bool FillPage(std::string_view page, std::string_view title, std::string_view moduleName, std::string_view families, str& out, str& outError) {
		out = str(page);
		const str familyList = families.empty() ? str() : std::format(" data-families=\"{}\"", EscapeText(families));
		const str boot = std::format("<script src=\"{}\" data-module=\"{}.js\"{}></script>", StartScript, EncodePath(moduleName), familyList);
		for (const auto& [mark, value] : {std::pair{TitleMark, EscapeText(title)}, std::pair{HeadMark, str()}, std::pair{BootMark, boot}}) {
			if (!Replace(out, mark, value)) {
				outError = std::format("the page template has no {} mark", mark);
				out.clear();
				return false;
			}
		}
		return true;
	}

} // namespace Shalltear::WebSteps
