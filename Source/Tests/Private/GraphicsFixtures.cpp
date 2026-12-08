#include "TestsPCH.h"

#include "GraphicsFixtures.h"

#include "Checkout.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"

#include <cctype>
#include <filesystem>

using namespace Shalltear;

bool GraphicsFixtures::OnSwiftShader() {
	const RHI::Device* device = RenderSystem::GetDevice();
	if (!device) {
		return false;
	}
	str name = device->GetSelectedAdapter().name;
	for (char& c : name) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return name.find("swiftshader") != str::npos;
}

bool GraphicsFixtures::OnParavirtualMetal() {
	const RHI::Device* device = RenderSystem::GetDevice();
	if (!device) {
		return false;
	}
	str name = device->GetSelectedAdapter().name;
	for (char& c : name) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return name.find("paravirtual") != str::npos;
}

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
