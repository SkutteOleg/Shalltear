#include "Shalltear/Editor/ScriptLanguageOps.h"

#include "Shalltear/Core/Log.h"

#include "Shalltear/Editor/ProjectOps.h"

#include <algorithm>
#include <bit>

namespace Shalltear::ScriptLanguageOps {

	namespace {

		constexpr u32 MAX_LANGUAGES = 31;

		size_t Counted(std::span<const Language> languages) {
			return std::min<size_t>(languages.size(), MAX_LANGUAGES);
		}

	} // anonymous namespace

	void ListLanguages(std::span<const PackageOps::PackageManifest> catalogue, Vector<Language>& out) {
		out.clear();
		out.push_back({str(CppName), {}});
		for (const PackageOps::PackageManifest& manifest : catalogue) {
			if (!manifest.language.empty() && !manifest.bridge) {
				out.push_back({manifest.language, manifest.name});
			}
		}
	}

	void ListChoices(u32 languageCount, Vector<u32>& out) {
		out.clear();
		const u32 count = std::min(languageCount, MAX_LANGUAGES);
		const u32 fullSet = (1u << count) - 1u;
		for (u32 size = 1; size <= count; ++size) {
			for (u32 choice = 1; choice <= fullSet; ++choice) {
				if (static_cast<u32>(std::popcount(choice)) == size) {
					out.push_back(choice);
				}
			}
		}
		out.push_back(0);
	}

	str DescribeChoice(std::span<const Language> languages, u32 choice) {
		Vector<str> names;
		NamesOf(languages, choice, names);
		if (names.empty()) {
			return "None";
		}
		str text;
		for (size_t index = 0; index < names.size(); ++index) {
			if (index > 0) {
				text += index + 1 == names.size() ? " and " : ", ";
			}
			text += names[index];
		}
		return text;
	}

	u32 ChoiceOf(std::span<const Language> languages, std::span<const str> names) {
		u32 choice = 0;
		for (size_t index = 0; index < Counted(languages); ++index) {
			if (std::find(names.begin(), names.end(), languages[index].name) != names.end()) {
				choice |= 1u << index;
			}
		}
		return choice;
	}

	void NamesOf(std::span<const Language> languages, u32 choice, Vector<str>& out) {
		out.clear();
		for (size_t index = 0; index < Counted(languages); ++index) {
			if ((choice & (1u << index)) != 0) {
				out.push_back(languages[index].name);
			}
		}
	}

	u32 GetProjectChoice(std::span<const Language> languages) {
		const str projectPath = ProjectOps::GetMountedProjectPath();
		Vector<str> enabled;
		PackageOps::ReadEnabledSet(enabled);
		u32 choice = 0;
		for (size_t index = 0; index < Counted(languages); ++index) {
			const Language& language = languages[index];
			const bool on = language.packageName.empty() ? ScriptProjectOps::HasScriptProject(projectPath)
														 : std::find(enabled.begin(), enabled.end(), language.packageName) != enabled.end();
			choice |= on ? 1u << index : 0u;
		}
		return choice;
	}

	bool SetProjectChoice(std::span<const PackageOps::PackageManifest> catalogue, std::span<const Language> languages, u32 choice,
						  const ScriptProjectOps::ScaffoldOptions& scaffold, LanguageChange& out) {
		out = {};
		const str projectPath = ProjectOps::GetMountedProjectPath();
		if (projectPath.empty()) {
			return false;
		}
		const u32 current = GetProjectChoice(languages);
		bool succeeded = true;
		for (size_t index = 0; index < Counted(languages); ++index) {
			const u32 bit = 1u << index;
			const bool wanted = (choice & bit) != 0;
			if (wanted == ((current & bit) != 0)) {
				continue;
			}
			const Language& language = languages[index];
			if (!language.packageName.empty()) {
				Vector<str> blockers;
				if (!PackageOps::SetPackageEnabled(catalogue, language.packageName, wanted, blockers)) {
					SLT_LOG_WARN("Editor", "couldn't turn {} {}", language.name, wanted ? "on" : "off");
					succeeded = false;
					continue;
				}
				out.restart = true;
				continue;
			}
			if (wanted && !ScriptProjectOps::HasScriptFiles(projectPath)) {
				ScriptProjectOps::ScaffoldResult result;
				if (!ScriptProjectOps::ScaffoldScriptProject(projectPath, scaffold, result)) {
					succeeded = false;
					continue;
				}
				out.written = std::move(result.written);
				continue;
			}
			ScriptProjectOps::ScriptSettings settings = ScriptProjectOps::ReadScriptSettings(projectPath);
			settings.enabled = wanted;
			succeeded = ScriptProjectOps::WriteScriptSettings(projectPath, settings) && succeeded;
			out.restart = out.restart || !wanted;
		}
		return succeeded;
	}

} // namespace Shalltear::ScriptLanguageOps
