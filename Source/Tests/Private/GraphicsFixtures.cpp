#include "TestsPCH.h"

#include "GraphicsFixtures.h"

#include "Checkout.h"

#include "Shalltear/Core/FileSystem.h"

#include <filesystem>

using namespace Shalltear;

bool GraphicsFixtures::ImportShader(ShaderAsset& shader, const char* fileName) {
	const std::filesystem::path fixtures = Checkout::Find("Source/Tests/Fixtures/Graphics");
	const std::filesystem::path engineAssets = Checkout::Find("EngineAssets");
	if (fixtures.empty()) {
		return false;
	}
	const bool mountEngine = FileSystem::Resolve(Path("engine://Shaders")).ToString().find("://") != str::npos && !engineAssets.empty();
	if (mountEngine) {
		FileSystem::Mount("engine", Path(engineAssets.generic_string()));
	}
	const std::filesystem::path source = fixtures / fileName;
	const bool imported = std::filesystem::exists(source) && shader.Import(Path(source.generic_string()));
	if (mountEngine) {
		FileSystem::Unmount("engine");
	}
	return imported;
}
