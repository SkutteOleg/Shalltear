#include "Web/WebSteps.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ImageEncoding.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection/TypeInfo.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "BuildIcon.h"
#include "CookFamilies.h"
#include "Targets/WebTarget.h"
#include "Web/WebPage.h"
#include "Web/WebToolchain.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <system_error>
#include <utility>

namespace Shalltear::WebSteps {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view NoticesFile = "THIRD-PARTY-NOTICES.txt";
		constexpr std::string_view WebNoticesFile = "THIRD-PARTY-NOTICES-Web.txt";

		str Setting(const BuildContext& context, std::string_view key, std::string_view fallback) {
			const ResolvedSetting* setting = context.profile ? context.profile->Find(key) : nullptr;
			return setting && !setting->value.empty() ? setting->value : str(fallback);
		}

		bool Move(const fs::path& from, const fs::path& to, str& error) {
			std::error_code ec;
			fs::create_directories(to.parent_path(), ec);
			fs::remove(to, ec);
			fs::rename(from, to, ec);
			if (ec) {
				error = std::format("couldn't move '{}' to '{}': {}", from.generic_string(), to.generic_string(), ec.message());
				return false;
			}
			return true;
		}

		bool WriteBytes(const fs::path& path, std::span<const u8> bytes) {
			Buffer buffer(bytes.size(), MemTag::Editor);
			if (!bytes.empty()) {
				std::memcpy(buffer.data, bytes.data(), bytes.size());
			}
			return FileSystem::WriteFile(Path(path.generic_string()), buffer);
		}

		bool WriteIcons(BuildContext& context, const fs::path& output) {
			if (!BuildIcon::HasIcon(context)) {
				return false;
			}
			TextureAsset source;
			if (!BuildIcon::LoadSource(context, 512, source)) {
				return false;
			}
			for (const auto& [name, size] : {std::pair{"icon-192.png", 192u}, std::pair{"icon-512.png", 512u}, std::pair{"favicon.png", 32u}}) {
				Vector<u8> rgba{GetMemoryResource(MemTag::Editor)};
				BuildIcon::Fit(source, size, size, rgba);
				Vector<u8> png{GetMemoryResource(MemTag::Editor)};
				const Vec2I extent(static_cast<i32>(size), static_cast<i32>(size));
				if (!ImageEncoding::EncodePNG(rgba, extent, png) || !WriteBytes(output / name, png)) {
					context.AddIssue(BuildIssueSeverity::Warning, "icon", std::format("couldn't write the page's '{}'", name));
					return false;
				}
			}
			return true;
		}

		str FindWebNotices(const BuildContext& context) {
			Vector<str> folders{GetMemoryResource(MemTag::Editor)};
			if (!context.sdkRoot.empty()) {
				folders.push_back(context.sdkRoot);
				folders.push_back(context.sdkRoot + "/bin");
			}
			if (str editorDir = ScriptProjectOps::GetEditorBinaryDirectory(); !editorDir.empty()) {
				folders.push_back(std::move(editorDir));
			}
			std::error_code ec;
			for (const str& folder : folders) {
				const str candidate = folder + "/" + str(WebNoticesFile);
				if (fs::is_regular_file(fs::path{candidate}, ec)) {
					return candidate;
				}
			}
			return {};
		}

		Vec2I FixedAspect(const BuildContext& context) {
			if (Setting(context, "canvasSize", "FillThePage") != "Fixed") {
				return {};
			}
			return WebTarget::PlayerResolution();
		}

		BuildStepStatus StageStep(BuildContext& context) {
			const fs::path output(context.stagingDir);
			std::error_code ec;
			for (std::string_view suffix : {std::string_view(".js"), std::string_view(".wasm")}) {
				if (!fs::is_regular_file(output / (context.executableName + str(suffix)), ec)) {
					context.AddIssue(BuildIssueSeverity::Error, "",
									 std::format("the compile wrote no '{}{}' into '{}'", context.executableName, suffix, context.stagingDir));
					return BuildStepStatus::Failed;
				}
			}
			str templateName;
			str templateDir;
			const str page = WebTarget::ReadPageTemplate(context.projectRoot, Setting(context, "pageTemplate", ""), templateName, &templateDir);
			const str loader = FileSystem::ReadTextFile(Path(str(WebPage::TemplateFolder) + "/" + str(WebPage::LoaderScript)), MemTag::Editor);
			const str worker = FileSystem::ReadTextFile(Path(str(WebPage::TemplateFolder) + "/" + str(WebPage::IsolationScript)), MemTag::Editor);
			if (page.empty() || loader.empty() || worker.empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "pageTemplate",
								 page.empty() ? std::format("page template '{}' couldn't be read", templateName)
											  : str(WebPage::TemplateFolder) + " wasn't found (is engine:// mounted?)");
				return BuildStepStatus::Failed;
			}
			str error;
			if (!WebPage::CheckTemplate(page, templateName, error)) {
				context.AddIssue(BuildIssueSeverity::Error, "pageTemplate", error);
				return BuildStepStatus::Failed;
			}

			const fs::path builds = output / WebPage::BuildsFolder;
			const fs::path staging = builds / ".staging";
			fs::remove_all(staging, ec);
			fs::create_directories(staging, ec);
			str families;
			for (const str& name : {context.executableName + ".js", context.executableName + ".wasm"}) {
				if (fs::is_regular_file(output / name, ec) && !Move(output / name, staging / name, error)) {
					context.AddIssue(BuildIssueSeverity::Error, "", error);
					return BuildStepStatus::Failed;
				}
			}
			const str notices = FindWebNotices(context);
			if (notices.empty()) {
				context.AddIssue(BuildIssueSeverity::Error, "",
								 std::format("'{}' was not found in the Web SDK ({}) or by the editor. Build the Web SDK tree again.", WebNoticesFile,
											 context.sdkRoot));
				return BuildStepStatus::Failed;
			}
			fs::remove(output / NoticesFile, ec);
			if (context.extraThirdPartyNotices.empty()) {
				fs::copy_file(fs::path{notices}, staging / NoticesFile, fs::copy_options::overwrite_existing, ec);
				if (ec) {
					context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't stage '{}' ({})", notices, ec.message()));
					return BuildStepStatus::Failed;
				}
			} else {
				str combined = FileSystem::ReadTextFile(Path(notices), MemTag::Editor);
				if (combined.empty()) {
					context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't read '{}'", notices));
					return BuildStepStatus::Failed;
				}
				for (const str& extra : context.extraThirdPartyNotices) {
					if (extra.empty()) {
						continue;
					}
					if (!combined.empty() && combined.back() != '\n') {
						combined.push_back('\n');
					}
					combined += "\n================================================================================\n\n";
					combined += extra;
				}
				if (!FileSystem::WriteTextFile(Path((staging / NoticesFile).generic_string()), combined)) {
					context.AddIssue(BuildIssueSeverity::Error, "", std::format("couldn't write '{}'", (staging / NoticesFile).generic_string()));
					return BuildStepStatus::Failed;
				}
			}
			const fs::path tree(context.intermediateDir);
			const str debugName = context.executableName + ".wasm.debug.wasm";
			const fs::path pendingSymbols = tree / "symbols" / "pending" / (context.executableName + ".symbols");
			fs::remove(tree / debugName, ec);
			fs::remove(pendingSymbols, ec);
			if ((fs::is_regular_file(output / debugName, ec) && !Move(output / debugName, tree / debugName, error)) ||
				(fs::is_regular_file(output / (context.executableName + ".js.symbols"), ec) &&
				 !Move(output / (context.executableName + ".js.symbols"), pendingSymbols, error))) {
				context.AddIssue(BuildIssueSeverity::Error, "", error);
				return BuildStepStatus::Failed;
			}
			Vector<str> downloads{GetMemoryResource(MemTag::Editor)};
			downloads.push_back(context.executableName + ".wasm");
			for (TextureFamily family : {TextureFamily::Desktop, TextureFamily::Mobile}) {
				for (size_t count : {size_t(1), size_t(2)}) {
					const str name = CookFamilies::PackageName(family, count);
					if (!fs::is_regular_file(output / "Data" / name, ec)) {
						continue;
					}
					if (!Move(output / "Data" / name, staging / name, error)) {
						context.AddIssue(BuildIssueSeverity::Error, "", error);
						return BuildStepStatus::Failed;
					}
					downloads.push_back(name);
					if (count == 2) {
						families += (families.empty() ? "" : " ") + str(CookFamilies::NameOf(family));
					}
				}
			}
			fs::remove(output / "Data", ec);
			fs::remove(output / "ShalltearStart.js", ec);
			const fs::path script = staging / (context.executableName + ".js");
			const str scriptText = FileSystem::ReadTextFile(Path(script.generic_string()), MemTag::Editor);
			if (!FileSystem::WriteTextFile(Path(script.generic_string()), WebPage::WithoutIncludeComments(scriptText))) {
				context.AddIssue(BuildIssueSeverity::Error, "", "couldn't write '" + script.generic_string() + "'");
				return BuildStepStatus::Failed;
			}
			if (!FileSystem::WriteTextFile(Path((staging / WebPage::LoaderScript).generic_string()), loader)) {
				context.AddIssue(BuildIssueSeverity::Error, "", "couldn't write the loader into '" + staging.generic_string() + "'");
				return BuildStepStatus::Failed;
			}

			str id;
			Vector<WebPage::BuildFile> placed{GetMemoryResource(MemTag::Editor)};
			u32 older = 0;
			const bool keepPrevious = Setting(context, "keepPreviousBuilds", "false") == "true";
			if (!WebPage::PlaceBuild(builds.generic_string(), staging.generic_string(), id, placed, older, error, keepPrevious)) {
				context.AddIssue(BuildIssueSeverity::Error, "", error);
				return BuildStepStatus::Failed;
			}
			if (fs::is_regular_file(pendingSymbols, ec)) {
				const fs::path kept = tree / "symbols" / id / pendingSymbols.filename();
				if (!Move(pendingSymbols, kept, error)) {
					context.AddIssue(BuildIssueSeverity::Error, "", error);
					return BuildStepStatus::Failed;
				}
				fs::remove(pendingSymbols.parent_path(), ec);
				context.Log("symbol map: " + kept.generic_string());
			}
			if (fs::is_regular_file(tree / debugName, ec)) {
				context.Log("DWARF for a browser's debugger: " + (tree / debugName).generic_string());
			}

			str productName;
			u64 created = 0;
			ProjectOps::ReadProjectFile(context.projectRoot, productName, created);
			WebPage::PageValues values;
			values.title = productName.empty() ? context.executableName : productName;
			values.buildFolder = str(WebPage::BuildsFolder) + "/" + id;
			values.moduleName = context.executableName;
			values.families = families;
			values.floor = WebToolchain::FloorText();
			values.isolationWorker = Setting(context, "isolationServiceWorker", "true") == "true";
			values.dataCaching = Setting(context, "dataCaching", "true") == "true";
			for (const WebPage::BuildFile& file : placed) {
				if (std::find(downloads.begin(), downloads.end(), file.name) != downloads.end()) {
					values.downloads.push_back(file);
				}
			}
			values.icons = WriteIcons(context, output);
			values.fixedAspect = FixedAspect(context);
			str filled;
			if (!WebPage::Fill(page, values, filled, error)) {
				context.AddIssue(BuildIssueSeverity::Error, "pageTemplate", error);
				return BuildStepStatus::Failed;
			}
			fs::remove(output / WebPage::IsolationScript, ec);
			const bool written = FileSystem::WriteTextFile(Path((output / "index.html").generic_string()), filled) &&
								 (!values.isolationWorker || FileSystem::WriteTextFile(Path((output / WebPage::IsolationScript).generic_string()), worker)) &&
								 FileSystem::WriteTextFile(Path((output / "_headers").generic_string()), WebPage::HeadersFile()) &&
								 FileSystem::WriteTextFile(Path((output / "manifest.webmanifest").generic_string()), WebPage::Manifest(values.title, values.icons));
			if (!written) {
				context.AddIssue(BuildIssueSeverity::Error, "", "couldn't write the page into '" + context.stagingDir + "'");
				return BuildStepStatus::Failed;
			}
			if (!templateDir.empty() && !WebPage::StageTemplateAssets(templateDir, context.stagingDir, error)) {
				context.AddIssue(BuildIssueSeverity::Error, "pageTemplate", error);
				return BuildStepStatus::Failed;
			}

			Vector<str> machinePaths{GetMemoryResource(MemTag::Editor)};
			for (const str& path : {context.projectRoot, context.stagingDir, context.intermediateDir, context.sdkRoot, WebToolchain::FindCheckout(),
									WebToolchain::DiscoverTools().root}) {
				if (!path.empty()) {
					machinePaths.push_back(path);
				}
			}
			Vector<str> problems{GetMemoryResource(MemTag::Editor)};
			WebPage::CheckArtifact(context.stagingDir, values, machinePaths, problems);
			for (const str& problem : problems) {
				context.AddIssue(BuildIssueSeverity::Error, "", problem);
			}
			if (!problems.empty()) {
				return BuildStepStatus::Failed;
			}
			if (Setting(context, "compressedCopies", "false") == "true") {
				Vector<str> compressed{GetMemoryResource(MemTag::Editor)};
				for (const str& name : {context.executableName + ".wasm", context.executableName + ".js", str(WebPage::LoaderScript)}) {
					compressed.push_back((builds / id / name).generic_string());
				}
				const WebToolchain::Discovery tools = WebToolchain::DiscoverTools();
				const WebToolchain::Found* node = tools.Get(WebToolchain::Tool::Node);
				if (!node || node->status != WebToolchain::Status::Found ||
					!WebPage::WriteCompressedCopies(node->folder + "/" + WebToolchain::GetProgram(WebToolchain::Tool::Node), context.intermediateDir, compressed, error)) {
					context.AddIssue(BuildIssueSeverity::Error, "compressedCopies", error.empty() ? str("Compressed Copies needs Node.js (the Web tools)") : error);
					return BuildStepStatus::Failed;
				}
				context.Log(std::format("compressed copies (.br, .gz) of {} file(s) in {}", compressed.size(), values.buildFolder));
			}
			context.Log(std::format("page: index.html -> {}/{} ({} older build(s) kept in {})", values.buildFolder, WebPage::LoaderScript, older,
									WebPage::BuildsFolder));
			return BuildStepStatus::Succeeded;
		}

	} // anonymous namespace

	void Register() {
		BuildStepRegistry::Register("web-stage", BuildPhase::Stage, &StageStep, nullptr, WebTarget::Id);
	}

} // namespace Shalltear::WebSteps
