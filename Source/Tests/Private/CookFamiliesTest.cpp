#include "TestsPCH.h"

#include "ScopedImportCostThreshold.h"
#include "TestImages.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Editor/CookOps.h"

#include "CookFamilies.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <span>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	str ReadBytes(const fs::path& path) {
		std::ifstream file(path, std::ios::binary);
		return str(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}

	bool Contains(const str& haystack, std::span<const u8> needle) {
		return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
						   [](char a, u8 b) { return static_cast<u8>(a) == b; }) != haystack.end();
	}

	class CookFamiliesTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_families_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();
		}

		void TearDown() override {
			AssetDatabase::Terminate();
			FileSystem::Unmount("project");
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		Guid StageTexture() {
			Vector<u8> rgba{GetMemoryResource(MemTag::Asset)};
			rgba.resize(8 * 8 * 4);
			for (u32 texel = 0; texel < 64; ++texel) {
				rgba[texel * 4] = static_cast<u8>((texel % 8) * 30);
				rgba[texel * 4 + 1] = static_cast<u8>((texel / 8) * 30);
				rgba[texel * 4 + 2] = 90;
				rgba[texel * 4 + 3] = 255;
			}
			TestImages::WriteTGA(_root / "Grid.tga", 8, 8, rgba.data());
			return AssetDatabase::EnsureAssetIdentity(Path("project://Grid.tga"));
		}

		static Vector<u8> DesktopBlocks() {
			Vector<u8> blocks{GetMemoryResource(MemTag::Editor)};
			Asset* asset = AssetDatabase::LoadAsset(Path("project://Grid.tga"));
			if (asset && asset->GetAssetTypeId() == StringHash("TextureAsset")) {
				blocks = static_cast<TextureAsset*>(asset)->pixels;
			}
			if (asset) {
				AssetDatabase::UnloadAsset(asset);
			}
			return blocks;
		}

		static Vector<u8> MobileBlocks(const Guid& guid) {
			Vector<u8> blocks{GetMemoryResource(MemTag::Editor)};
			Asset* asset = AssetDatabase::ImportForTextureFamily(guid, TextureFamily::Mobile);
			if (asset && asset->GetAssetTypeId() == StringHash("TextureAsset")) {
				blocks = static_cast<TextureAsset*>(asset)->pixels;
			}
			if (asset) {
				Delete(asset);
			}
			return blocks;
		}

		std::map<str, fs::file_time_type> LibraryFiles() const {
			std::map<str, fs::file_time_type> files;
			std::error_code ec;
			for (fs::recursive_directory_iterator it(_root / "Library", ec), end; !ec && it != end; it.increment(ec)) {
				if (it->is_regular_file(ec)) {
					files[it->path().generic_string()] = it->last_write_time(ec);
				}
			}
			return files;
		}
	};

} // anonymous namespace

TEST_F(CookFamiliesTest, TwoFamiliesMakeTwoPackages) {
	const Guid guid = StageTexture();
	ASSERT_TRUE(guid.IsValid());
	const Vector<u8> desktopBlocks = DesktopBlocks();
	const Vector<u8> mobileBlocks = MobileBlocks(guid);
	ASSERT_GE(desktopBlocks.size(), 16u);
	ASSERT_GE(mobileBlocks.size(), 16u);

	Vector<Guid> assets{GetMemoryResource(MemTag::Editor)};
	assets.push_back(guid);
	const CookOps::CookClosure closure = CookOps::CookClosure::Of(assets);
	const TextureFamily families[] = {TextureFamily::Desktop, TextureFamily::Mobile};
	Vector<CookFamilies::Package> packages{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(CookFamilies::Write(closure, CookOps::PakWriteDesc{}, families, (_root / "Data").generic_string(), packages, error)) << error;
	ASSERT_EQ(packages.size(), 2u);
	EXPECT_FALSE(fs::exists(_root / "Data" / "Content.slpak"));

	const str desktop = ReadBytes(_root / "Data" / "Content.Desktop.slpak");
	const str mobile = ReadBytes(_root / "Data" / "Content.Mobile.slpak");
	EXPECT_EQ(packages[0].bytes, desktop.size());
	EXPECT_EQ(packages[1].bytes, mobile.size());
	EXPECT_TRUE(Contains(desktop, std::span<const u8>(desktopBlocks.data(), 16)));
	EXPECT_FALSE(Contains(desktop, std::span<const u8>(mobileBlocks.data(), 16)));
	EXPECT_TRUE(Contains(mobile, std::span<const u8>(mobileBlocks.data(), 16)));
	EXPECT_FALSE(Contains(mobile, std::span<const u8>(desktopBlocks.data(), 16)));
	EXPECT_EQ(packages[1].report.familyAssets, 1u);
}

TEST_F(CookFamiliesTest, SecondCookReadsTheCache) {
	ScopedImportCostThreshold cacheAll(ScopedImportCostThreshold::CACHE_EVERYTHING);
	const Guid guid = StageTexture();
	ASSERT_TRUE(guid.IsValid());
	Vector<Guid> assets{GetMemoryResource(MemTag::Editor)};
	assets.push_back(guid);
	const CookOps::CookClosure closure = CookOps::CookClosure::Of(assets);
	const TextureFamily families[] = {TextureFamily::Desktop, TextureFamily::Mobile};
	Vector<CookFamilies::Package> packages{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(CookFamilies::Write(closure, CookOps::PakWriteDesc{}, families, (_root / "First").generic_string(), packages, error)) << error;
	const std::map<str, fs::file_time_type> filled = LibraryFiles();
	ASSERT_FALSE(filled.empty());

	AssetDatabase::CollectGarbage();
	ASSERT_TRUE(CookFamilies::Write(closure, CookOps::PakWriteDesc{}, families, (_root / "Second").generic_string(), packages, error)) << error;
	EXPECT_EQ(LibraryFiles(), filled);
	for (const char* name : {"Content.Desktop.slpak", "Content.Mobile.slpak"}) {
		EXPECT_EQ(ReadBytes(_root / "Second" / name), ReadBytes(_root / "First" / name)) << name;
	}
}

TEST_F(CookFamiliesTest, PackagesMatchMemoryCooks) {
	const Guid guid = StageTexture();
	ASSERT_TRUE(guid.IsValid());
	Vector<Guid> assets{GetMemoryResource(MemTag::Editor)};
	assets.push_back(guid);
	const CookOps::CookClosure closure = CookOps::CookClosure::Of(assets);
	const TextureFamily families[] = {TextureFamily::Desktop, TextureFamily::Mobile};
	Vector<CookFamilies::Package> packages{GetMemoryResource(MemTag::Editor)};
	str error;
	ASSERT_TRUE(CookFamilies::Write(closure, CookOps::PakWriteDesc{}, families, (_root / "Data").generic_string(), packages, error)) << error;
	ASSERT_EQ(packages.size(), 2u);
	for (const CookFamilies::Package& package : packages) {
		CookOps::PakWriteDesc desc;
		desc.textureFamily = package.family;
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		ASSERT_TRUE(CookOps::CookPackage(closure, desc, bytes, error, nullptr)) << error;
		const str written = ReadBytes(fs::path(package.path));
		EXPECT_EQ(package.bytes, bytes.size());
		EXPECT_TRUE(written == str(bytes.begin(), bytes.end())) << CookFamilies::NameOf(package.family);
	}
}
