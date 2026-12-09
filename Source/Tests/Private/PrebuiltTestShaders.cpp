#include "TestsPCH.h"

#include "PrebuiltTestShaders.h"

#include "Checkout.h"
#include "TestHelperProcess.h"

#include "Graphics/PrebuiltShaders.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/ImportTier.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/ShaderTarget.h"

#include "Metal/MetalShaderTranslator.h"
#include "Web/WebShaderTranslator.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace Shalltear;

namespace {

	constexpr const char* FIXTURE_FOLDER = "Fixtures/Graphics/";
	constexpr const char* NEW_SHADER = "New Shader.hlsl";

	bool WriteNewShaderSource(const std::filesystem::path& path) {
		ShaderAssetImporter importer;
		Buffer text;
		if (!importer.CreateAssetSource(text)) {
			return false;
		}
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file.write(reinterpret_cast<const char*>(text.data), static_cast<std::streamsize>(text.size));
		return static_cast<bool>(file);
	}

} // anonymous namespace

int Shalltear::TestHelpers::CookTestShaders(const char* output, const char* targetName) {
	namespace fs = std::filesystem;
	if (!output) {
		std::fprintf(stderr, "usage: %s <file> [wgsl|msl]\n", COOK_TEST_SHADERS_FLAG);
		return 2;
	}
	const bool cookMSL = targetName && (std::strcmp(targetName, "msl") == 0 || std::strcmp(targetName, "MSL") == 0);
	const ShaderTarget shaderTarget = cookMSL ? ShaderTarget::MSL : ShaderTarget::WGSL;
	const char* targetLabel = cookMSL ? "MSL" : "WGSL";
	const fs::path engineAssets = Checkout::Find("EngineAssets");
	const fs::path fixtures = Checkout::Find("Source/Tests/Fixtures/Graphics");
	if (engineAssets.empty() || fixtures.empty()) {
		std::fprintf(stderr, "EngineAssets or Source/Tests/Fixtures/Graphics not found. Run from inside checkout\n");
		return 3;
	}
	ImportTier::Install();
	TypeRegistry::RegisterPendingTypes();
	if (cookMSL) {
		if (!MetalShaderTranslator::Install()) {
			std::fprintf(stderr, "MetalShaderTranslator is unavailable in this build\n");
			return 4;
		}
	} else if (!WebShaderTranslator::Install()) {
		std::fprintf(stderr, "Tint not found. Fix: python Scripts/fetch_prebuilt.py --web\n");
		return 4;
	}

	auto uninstallTranslator = [cookMSL]() {
		if (cookMSL) {
			MetalShaderTranslator::Uninstall();
		} else {
			WebShaderTranslator::Uninstall();
		}
	};

	std::error_code ec;
	const fs::path root = fs::temp_directory_path() /
						  ("shalltear_test_shaders_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(root / FIXTURE_FOLDER, ec);
	for (const auto& entry : fs::directory_iterator(fixtures, ec)) {
		if (entry.path().extension() == ".hlsl" || entry.path().extension() == ".hlsli") {
			fs::copy_file(entry.path(), root / FIXTURE_FOLDER / entry.path().filename(), fs::copy_options::overwrite_existing, ec);
		}
	}
	if (!WriteNewShaderSource(root / NEW_SHADER)) {
		std::fprintf(stderr, "%s couldn't be written\n", (root / NEW_SHADER).string().c_str());
		uninstallTranslator();
		fs::remove_all(root, ec);
		return 6;
	}
	FileSystem::Mount("project", Path(root.generic_string()));
	FileSystem::Mount("engine", Path(engineAssets.generic_string()));
	AssetDatabase::Initialize();

	std::vector<str> sources{"project://" + str(NEW_SHADER)};
	for (const auto& entry : fs::directory_iterator(root / FIXTURE_FOLDER, ec)) {
		if (entry.path().extension() == ".hlsl") {
			sources.push_back("project://" + str(FIXTURE_FOLDER) + entry.path().filename().generic_string());
		}
	}
	for (const auto& entry : fs::recursive_directory_iterator(engineAssets / "Shaders", ec)) {
		if (entry.path().extension() == ".hlsl") {
			sources.push_back("engine://Shaders/" + entry.path().lexically_relative(engineAssets / "Shaders").generic_string());
		}
	}
	std::sort(sources.begin(), sources.end());

	const bool sameAsHostTarget = shaderTarget == AssetDatabase::GetDefaultShaderTarget();
	std::vector<const ShaderAsset*> written;
	std::vector<ShaderAsset*> owned;
	u32 skipped = 0;
	for (const str& source : sources) {
		const Guid guid = AssetDatabase::EnsureAssetIdentity(Path(source));
		Asset* translated = nullptr;
		if (guid.IsValid()) {
			if (sameAsHostTarget) {
				translated = AssetDatabase::LoadAssetByGuid(guid);
			} else {
				translated = AssetDatabase::ImportForShaderTarget(guid, shaderTarget);
				if (translated) {
					owned.push_back(static_cast<ShaderAsset*>(translated));
				}
			}
		}
		if (!translated) {
			std::printf("skipped %s (no %s form)\n", source.c_str(), targetLabel);
			++skipped;
			continue;
		}
		written.push_back(static_cast<const ShaderAsset*>(translated));
	}
	Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
	str error;
	const bool built = !written.empty() && PrebuiltShaders::Write({written.data(), written.size()}, bytes, error);
	if (written.empty()) {
		error = "no shaders cooked";
	}
	for (ShaderAsset* shader : owned) {
		Delete(shader);
	}

	AssetDatabase::Terminate();
	FileSystem::Unmount("engine");
	FileSystem::Unmount("project");
	uninstallTranslator();
	fs::remove_all(root, ec);
	if (!built) {
		std::fprintf(stderr, "test shaders weren't written: %s\n", error.c_str());
		return 5;
	}
	const fs::path target(output);
	const fs::path partial = target.string() + ".partial";
	{
		std::ofstream file(partial, std::ios::binary | std::ios::trunc);
		file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!file) {
			std::fprintf(stderr, "%s couldn't be written\n", partial.string().c_str());
			return 6;
		}
	}
	fs::rename(partial, target, ec);
	if (ec) {
		std::fprintf(stderr, "%s couldn't be replaced: %s\n", target.string().c_str(), ec.message().c_str());
		return 6;
	}
	std::printf("cooked %zu shader(s) into %s (%u skipped, %zu bytes)\n", written.size(), target.string().c_str(), skipped, bytes.size());
	return 0;
}
