#include "Shalltear/Editor/ScriptLanguageOps.h"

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

} // namespace Shalltear::ScriptLanguageOps
