#include "CookFamilies.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/FileSystem.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"

#include "PackageStream.h"

#include <filesystem>
#include <format>
#include <system_error>
#include <utility>

namespace Shalltear::CookFamilies {

	std::string_view NameOf(TextureFamily family) {
		return family == TextureFamily::Mobile ? "Mobile" : "Desktop";
	}

	void Collect(const IBuildTarget* target, const ResolvedProfile* profile, Vector<TextureFamily>& out) {
		out.clear();
		for (TextureFamily family : {TextureFamily::Desktop, TextureFamily::Mobile}) {
			if (target && profile ? target->UsesTextureFamily(*profile, family) : family == TextureFamily::Desktop) {
				out.push_back(family);
			}
		}
	}

	str PackageName(TextureFamily family, size_t familyCount) {
		return familyCount > 1 ? std::format("Content.{}.slpak", NameOf(family)) : str("Content.slpak");
	}

	bool Write(const CookOps::CookClosure& closure, const CookOps::PakWriteDesc& desc, std::span<const TextureFamily> families, const str& folder,
			   Vector<Package>& out, str& outError) {
		out.clear();
		std::error_code ec;
		std::filesystem::create_directories(std::filesystem::path(folder), ec);
		for (TextureFamily family : families) {
			CookOps::PakWriteDesc familyDesc = desc;
			familyDesc.textureFamily = family;
			Package package;
			package.family = family;
			package.path = folder + "/" + PackageName(family, families.size());
			str error;
			if (!CookOps::CookPackageToFile(closure, familyDesc, package.path, error, &package.report)) {
				outError = families.size() > 1 ? std::format("the {} cook failed: {}", NameOf(family), error) : "the cook failed: " + error;
				return false;
			}
			if (!AssetDatabase::ValidatePackage(Path(package.path), {closure.assets.data(), closure.assets.size()}, error)) {
				outError = "the cook produced a package this build cannot read: " + error;
				return false;
			}
			package.bytes = package.report.fileBytes;
			out.push_back(std::move(package));
		}
		return true;
	}

} // namespace Shalltear::CookFamilies
