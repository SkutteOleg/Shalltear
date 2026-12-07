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

int Shalltear::TestHelpers::CookTestShaders(const char* output) {
	namespace fs = std::filesystem;
	if (!output) {
		std::fprintf(stderr, "usage: %s <file>\n", COOK_TEST_SHADERS_FLAG);
		return 2;
	}
	const fs::path engineAssets = Checkout::Find("EngineAssets");
	const fs::path fixtures = Checkout::Find("Source/Tests/Fixtures/Graphics");
	if (engineAssets.empty() || fixtures.empty()) {
		std::fprintf(stderr, "EngineAssets or Source/Tests/Fixtures/Graphics not found. Run from inside checkout\n");
		return 3;
	}
	ImportTier::Install();
	TypeRegistry::RegisterPendingTypes();
	if (!WebShaderTranslator::Install()) {
		std::fprintf(stderr, "Tint not found. Fix: python Scripts/fetch_prebuilt.py --web\n");
		return 4;
	}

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
		WebShaderTranslator::Uninstall();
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

	std::vector<ShaderAsset*> shaders;
	u32 skipped = 0;
	for (const str& source : sources) {
		const Guid guid = AssetDatabase::EnsureAssetIdentity(Path(source));
		Asset* translated = guid.IsValid() ? AssetDatabase::ImportForShaderTarget(guid, ShaderTarget::WGSL) : nullptr;
		if (!translated) {
			std::printf("skipped %s (no WGSL form)\n", source.c_str());
			++skipped;
			continue;
		}
		shaders.push_back(static_cast<ShaderAsset*>(translated));
	}
	Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
	str error;
	const std::vector<const ShaderAsset*> written(shaders.begin(), shaders.end());
	const bool built = PrebuiltShaders::Write({written.data(), written.size()}, bytes, error);
	for (ShaderAsset* shader : shaders) {
		Delete(shader);
	}

	AssetDatabase::Terminate();
	FileSystem::Unmount("engine");
	FileSystem::Unmount("project");
	WebShaderTranslator::Uninstall();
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
	std::printf("cooked %zu shader(s) into %s (%u skipped, %zu bytes)\n", shaders.size(), target.string().c_str(), skipped, bytes.size());
	return 0;
}
