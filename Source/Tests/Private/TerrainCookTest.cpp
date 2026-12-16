#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "CookHarness.h"
#include "DeviceLossHarness.h"
#include "TerrainFixtures.h"
#include "TestImages.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/AssetImporter.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Module/ModuleSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Editor/CookOps.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"
#include "Shalltear/Terrain/TerrainTileAsset.h"

#include "Assets/CookHooks.h"
#include "Assets/CookedAssets.h"
#include "Assets/TileAssetAccess.h"
#include "Derive/PageTextures.h"
#include "Encode/Encode.h"
#include "FarCache/FarCache.h"
#include "Layers/LayerPack.h"
#include "Derive/PageDetails.h"
#include "Sources/CookedSource.h"
#include "Sources/EditorSource.h"
#include "Sources/TileReader.h"
#include "TerrainPackage.h"
#include "TerrainShaders.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>

SLT_DECLARE_LINKED_PACKAGE(Terrain)

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace TerrainTest;

namespace {

	constexpr i32 SIDE = 3;

	class TestTileImporter final : public IAssetImporter {
	public:
		StringHash GetAssetType() const override { return TerrainTileAsset::GetReflectType()->name; }

		Asset* Import(const Path& sourcePath) override {
			TerrainTools::TileHeader header;
			if (!TerrainTools::LoadTileHeader(sourcePath, header)) {
				return nullptr;
			}
			TerrainTileAsset* asset = New<TerrainTileAsset>(MemTag::Asset);
			TileAssetAccess::SetPlace(*asset, header.x, header.z, header.tilePages);
			return asset;
		}
	};

	struct Difference {
		u32 largest = 0;
		f64 mean = 0.0;
	};

	Difference Compare(std::span<const u8> a, std::span<const u8> b, u32 channels) {
		Difference difference;
		u64 sum = 0;
		u64 count = 0;
		for (size_t at = 0; at + 3 < a.size() && at + 3 < b.size(); at += 4) {
			for (u32 channel = 0; channel < channels; ++channel) {
				const u32 delta = static_cast<u32>(std::abs(static_cast<i32>(a[at + channel]) - static_cast<i32>(b[at + channel])));
				difference.largest = std::max(difference.largest, delta);
				sum += delta;
				++count;
			}
		}
		difference.mean = count > 0 ? static_cast<f64>(sum) / static_cast<f64>(count) : 0.0;
		return difference;
	}

	Vector<u8> DecodeTop(RHI::Format format, const Vector<u8>& chain) {
		Vector<u8> texels(static_cast<size_t>(PAGE_TEXELS) * PAGE_TEXELS * 4, u8{0}, GetMemoryResource(MemTag::Scene));
		if (format == RHI::Format::RGBA8Unorm) {
			std::copy(chain.begin(), chain.begin() + static_cast<std::ptrdiff_t>(texels.size()), texels.begin());
			return texels;
		}
		const TextureCodec* codec = TextureCodecs::Find(format);
		const std::span<const u8> blocks(chain.data(), static_cast<size_t>(PageMipBytesAt(format, 0)));
		if (!codec || !codec->decode || !codec->decode(format, blocks, Vec2I(static_cast<i32>(PAGE_TEXELS), static_cast<i32>(PAGE_TEXELS)), texels)) {
			texels.clear();
		}
		return texels;
	}

	bool SameHead(const PageData& a, const PageData& b) {
		if (a.flags != b.flags || a.heights != b.heights || a.surface != b.surface || !std::equal(std::begin(a.palette), std::end(a.palette), std::begin(b.palette))) {
			return false;
		}
		for (u32 node = 0; node < PAGE_NODE_COUNT; ++node) {
			if (a.nodes[node].lowest != b.nodes[node].lowest || a.nodes[node].highest != b.nodes[node].highest || a.nodes[node].error != b.nodes[node].error) {
				return false;
			}
		}
		return true;
	}

	class TerrainCookTest : public ::testing::Test {
	protected:
		std::unique_ptr<DeviceLossTest::ScopedLog> _log;
		std::filesystem::path _root;
		SettingsPaths _paths;
		char _token = 0;
		TestTileImporter _tileImporter;
		TerrainGrid _grid = ModelGrid(1);
		Vector<TerrainTools::TileFile> _files{GetMemoryResource(MemTag::Scene)};
		Vector<Guid> _tiles{GetMemoryResource(MemTag::Scene)};
		Vector<Guid> _layers{GetMemoryResource(MemTag::Scene)};
		Guid _terrain;
		Guid _texture;

		void SetUp() override {
			_log = std::make_unique<DeviceLossTest::ScopedLog>();
			_root = MakeTerrainScratch("terrain_cook");
			std::filesystem::create_directories(_root / "Assets" / "Ground");
			std::filesystem::create_directories(_root / "Library");
			FileSystem::WriteTextFile(Path((_root / "ProjectSettings.ini").generic_string()), "[Terrain]\nlayerTextureSize = 64\nmobileLayerTextureSize = 128\n");
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());
			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			FileSystem::Mount("project", Path(_root.generic_string()));
			CookHarness::WriteSyntheticEngineRoots(_root / "Engine");
			CookHarness::WriteEngineAsset(_root / "Engine", "Materials/Terrain.txt", TerrainMaterial.ToString().c_str());
			FileSystem::Mount("engine", Path((_root / "Engine").generic_string()));
			ModuleSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Terrain, &_token);
			AssetImporterRegistry::Register(_tileImporter.GetAssetType(), &_tileImporter, {".slterraintile"}, &_token);
			SetCookHooks(&TerrainTools::CookTilePages, &TerrainTools::CookFarPages, &_token);
			AssetDatabase::Initialize();
		}

		void TearDown() override {
			TerrainTools::ReleaseCookReaders();
			AssetDatabase::CollectGarbage();
			AssetDatabase::Terminate();
			ClearCookHooksOwnedBy(&_token);
			ShutdownPackage();
			AssetImporterRegistry::UnregisterOwnedBy(&_token);
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
			_log.reset();
		}

		void Stage(const str& trees = str()) {
			str error;
			TerrainTools::TileData tile;
			for (i32 z = 0; z < SIDE; ++z) {
				for (i32 x = 0; x < SIDE; ++x) {
					FillModelTile(tile, _grid, x, z);
					AddModelPlanes(tile, x, z);
					if (x == 1 && z == 1) {
						const u32 side = tile.GetSide();
						tile.holes.assign(static_cast<size_t>(side) * side, u8{0});
						for (u32 row = 100; row < 140; ++row) {
							std::fill_n(tile.holes.begin() + static_cast<std::ptrdiff_t>(row * side + 100), 40, u8{255});
						}
					}
					const std::filesystem::path path = _root / "Assets" / "Ground" / TileFileName(x, z);
					ASSERT_TRUE(TerrainTools::SaveTile(Path(path.generic_string()), tile, error)) << error;
					_files.push_back(TerrainTools::TileFile{x, z, Path(path.generic_string())});
				}
			}
			const u8 grass[4] = {40, 160, 60, 255};
			Vector<u8> pixels{GetMemoryResource(MemTag::Scene)};
			for (u32 at = 0; at < 32 * 32; ++at) {
				pixels.insert(pixels.end(), std::begin(grass), std::end(grass));
				pixels[pixels.size() - 3] = static_cast<u8>(120 + at % 64);
			}
			TestImages::WriteTGA(_root / "Assets" / "Grass.tga", 32, 32, pixels.data());
			AssetDatabase::ScanProjectDirectory();
			_texture = AssetDatabase::LookupGuid(Path("project://Assets/Grass.tga"));
			ASSERT_TRUE(_texture.IsValid());
			for (u32 index = 0; index < 3; ++index) {
				const str texture = index == 0
										? std::format(R"(, "color": {{"_handle": true, "pointeeType": "TextureAsset", "assetId": "{}"}})", _texture.ToString())
										: str();
				ASSERT_TRUE(FileSystem::WriteTextFile(Path(std::format("project://Assets/Layer{}.slterrainlayer", index)),
													  std::format(R"({{"_type": "TerrainLayer", "metallic": 0.{}, "surface": "Ground{}"{}}})", index, index, texture)));
			}
			AssetDatabase::ScanProjectDirectory();
			str tiles;
			str layers;
			for (const TerrainTools::TileFile& file : _files) {
				const Guid guid = AssetDatabase::LookupGuid(Path(std::format("project://Assets/Ground/{}", TileFileName(file.x, file.z))));
				ASSERT_TRUE(guid.IsValid());
				_tiles.push_back(guid);
				tiles += std::format("{}\"{} {} {}\"", tiles.empty() ? "" : ", ", file.x, file.z, guid.ToString());
			}
			for (u32 index = 0; index < 3; ++index) {
				const Guid guid = AssetDatabase::LookupGuid(Path(std::format("project://Assets/Layer{}.slterrainlayer", index)));
				ASSERT_TRUE(guid.IsValid());
				_layers.push_back(guid);
				layers += std::format(R"({}{{"_handle": true, "pointeeType": "TerrainLayer", "assetId": "{}"}})", layers.empty() ? "" : ", ", guid.ToString());
			}
			ASSERT_TRUE(FileSystem::WriteTextFile(
				Path("project://Assets/Ground.slterrain"),
				std::format(R"({{"_type": "TerrainAsset", "spacing": {}, "heightBase": {}, "heightStep": {}, "tilePages": {}, "layers": [{}], "trees": [{}], "tiles": [{}]}})",
							_grid.spacing, _grid.heightBase, _grid.heightStep, _grid.tilePages, layers, trees, tiles)));
			AssetDatabase::ScanProjectDirectory();
			_terrain = AssetDatabase::LookupGuid(Path("project://Assets/Ground.slterrain"));
			ASSERT_TRUE(_terrain.IsValid());
		}

		Vector<Guid> Roots() const {
			Vector<Guid> roots{GetMemoryResource(MemTag::Editor)};
			roots.push_back(_terrain);
			return roots;
		}

		void Cook(TextureFamily family, const char* name) {
			CookOps::CookClosure closure;
			str error;
			ASSERT_TRUE(CookOps::ComputeClosure(Roots(), closure, error, family)) << error << "\n"
																				  << _log->Delivered().Joined();
			CookOps::PakWriteDesc desc;
			desc.textureFamily = family;
			Vector<u8> package{GetMemoryResource(MemTag::Editor)};
			ASSERT_TRUE(CookOps::CookPackage(closure, desc, package, error)) << error;
			Buffer buffer(package.size(), MemTag::Editor);
			std::memcpy(buffer.data, package.data(), package.size());
			ASSERT_TRUE(FileSystem::WriteFile(Path((_root / name).generic_string()), buffer));
		}

		void Mount(const char* name) {
			AssetDatabase::CollectGarbage();
			AssetDatabase::Terminate();
			AssetDatabase::Initialize();
			str error;
			ASSERT_TRUE(AssetDatabase::MountPackage(Path((_root / name).generic_string()), error)) << error;
		}

		TerrainAsset* LoadTerrain() const { return static_cast<TerrainAsset*>(AssetDatabase::LoadAssetByGuid(_terrain)); }

		void Expected(TerrainTools::TileReader& reader, PageKey key, PageData& out) const {
			TerrainTools::PageTexels texels;
			str error;
			ASSERT_TRUE(TerrainTools::DeriveTilePage(reader, key, out, texels, error)) << error;
			TerrainTools::BuildTextureChain(texels.normals.values, 2, true, out.normals);
		}
	};

} // anonymous namespace

TEST_F(TerrainCookTest, TileRoundTripsThroughAPackage) {
	Stage();
	Cook(TextureFamily::Desktop, "Content.slpak");
	Mount("Content.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	const std::shared_ptr<const CookedTerrain> cooked = TerrainAssetAccess::GetCooked(*terrain);
	ASSERT_NE(cooked, nullptr);
	EXPECT_EQ(cooked->formats, PageFormatsFor(TextureFamily::Desktop));
	CookedSource source(*terrain, cooked);
	ASSERT_EQ(source.GetTiles().size(), static_cast<size_t>(SIDE * SIDE));

	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	u32 holes = 0;
	for (const TerrainTools::TileFile& file : _files) {
		const PageKey key{file.x, file.z, 0};
		PageData expected;
		Expected(reader, key, expected);
		PageData read;
		ASSERT_TRUE(source.Read(key, read)) << file.x << " " << file.z;
		EXPECT_TRUE(SameHead(read, expected)) << file.x << " " << file.z;
		holes += (read.flags & PAGE_FLAG_HOLES) != 0 ? 1u : 0u;
		const Difference normals = Compare(DecodeTop(cooked->formats.normals, read.normals), DecodeTop(RHI::Format::RGBA8Unorm, expected.normals), 2);
		const Difference weights = Compare(DecodeTop(cooked->formats.weights, read.weights), DecodeTop(RHI::Format::RGBA8Unorm, expected.weights), 4);
		EXPECT_LE(normals.largest, 12u) << file.x << " " << file.z;
		EXPECT_LT(normals.mean, 1.5) << file.x << " " << file.z;
		EXPECT_LE(weights.largest, 24u) << file.x << " " << file.z;
		EXPECT_LT(weights.mean, 1.5) << file.x << " " << file.z;
	}
	EXPECT_EQ(holes, 1u);
	EXPECT_EQ(source.GetLoadedTileCount(), static_cast<u32>(SIDE * SIDE));
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, DetailDensityRoundTripsThroughAPackage) {
	Stage();
	TerrainTools::TileData tile;
	str error;
	ASSERT_TRUE(TerrainTools::LoadTile(_files[0].path, tile, error)) << error;
	const u32 side = tile.GetSide();
	TerrainTools::TileDetailDensity painted;
	painted.kind = 1;
	painted.density.assign(static_cast<size_t>(side) * side, u8{0});
	for (u32 z = 10; z < 60; ++z) {
		for (u32 x = 20; x < 90; ++x) {
			painted.density[static_cast<size_t>(z) * side + x] = static_cast<u8>((x + z) % 200 + 50);
		}
	}
	tile.details.push_back(painted);
	ASSERT_TRUE(TerrainTools::SaveTile(_files[0].path, tile, error)) << error;
	Cook(TextureFamily::Desktop, "Content.slpak");
	Mount("Content.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	CookedSource source(*terrain, TerrainAssetAccess::GetCooked(*terrain));
	Vector<PageDetailPlane> planes{GetMemoryResource(MemTag::Scene)};
	ASSERT_TRUE(source.ReadDetails(PageKey{0, 0, 0}, planes));
	ASSERT_EQ(planes.size(), 1u);
	EXPECT_EQ(planes[0].kind, 1);
	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	Vector<PageDetailPlane> expected{GetMemoryResource(MemTag::Scene)};
	ASSERT_TRUE(TerrainTools::ReadPageDetails(reader, PageKey{0, 0, 0}, expected, error)) << error;
	ASSERT_EQ(expected.size(), 1u);
	EXPECT_EQ(planes[0].density, expected[0].density);
	EXPECT_EQ(planes[0].density[static_cast<size_t>(30) * PAGE_SAMPLES + 40], 120);
	ASSERT_TRUE(source.ReadDetails(PageKey{1, 1, 0}, planes));
	EXPECT_TRUE(planes.empty());
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, TreesRoundTripThroughAPackage) {
	Stage();
	TerrainTools::TileData tile;
	str error;
	ASSERT_TRUE(TerrainTools::LoadTile(_files[0].path, tile, error)) << error;
	for (u16 at = 0; at < 3; ++at) {
		TerrainTools::TileTree& tree = tile.trees.emplace_back();
		tree.kind = at;
		tree.x = static_cast<u16>(1000 + at * 9000);
		tree.z = 30000;
		tree.angle = static_cast<u8>(at * 40);
		tree.width = 100;
		tree.height = 150;
		tree.tint[1] = 200;
	}
	ASSERT_TRUE(TerrainTools::SaveTile(_files[0].path, tile, error)) << error;
	Cook(TextureFamily::Desktop, "Content.slpak");
	Mount("Content.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	CookedSource source(*terrain, TerrainAssetAccess::GetCooked(*terrain));
	Vector<PageTree> trees{GetMemoryResource(MemTag::Scene)};
	ASSERT_TRUE(source.ReadTrees(PageKey{0, 0, 0}, trees));
	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	Vector<PageTree> expected{GetMemoryResource(MemTag::Scene)};
	ASSERT_TRUE(TerrainTools::ReadPageTrees(reader, PageKey{0, 0, 0}, expected, error)) << error;
	ASSERT_EQ(trees.size(), 3u);
	ASSERT_EQ(expected.size(), 3u);
	EXPECT_EQ(std::memcmp(trees.data(), expected.data(), trees.size() * sizeof(PageTree)), 0);
	const u32 side = tile.GetSide();
	for (const PageTree& placed : trees) {
		const f64 cellX = (placed.x + 0.5) / 65536.0 * (side - 1);
		const f64 cellZ = (placed.z + 0.5) / 65536.0 * (side - 1);
		const u32 x0 = static_cast<u32>(cellX);
		const u32 z0 = static_cast<u32>(cellZ);
		const auto at = [&](u32 x, u32 z) { return static_cast<f32>(tile.heights[static_cast<size_t>(z) * side + x]); };
		const f32 steps = CellHeight(at(x0, z0), at(x0 + 1, z0), at(x0, z0 + 1), at(x0 + 1, z0 + 1), static_cast<f32>(cellX - x0), static_cast<f32>(cellZ - z0));
		EXPECT_NEAR(placed.y, _grid.heightBase + steps * _grid.heightStep, 1e-3f);
	}
	EXPECT_EQ(trees[1].kind, 1);
	EXPECT_EQ(trees[1].x, 10000);
	EXPECT_EQ(trees[2].angle, 80);
	EXPECT_EQ(trees[2].tint[1], 200);
	ASSERT_TRUE(source.ReadTrees(PageKey{1, 1, 0}, trees));
	EXPECT_TRUE(trees.empty());
	ASSERT_TRUE(source.ReadTrees(PageKey{0, 0, 1}, trees));
	EXPECT_TRUE(trees.empty());
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, ClosureHasTreePrefabs) {
	SceneSystem::Initialize();
	Handle<Scene> scene = SceneSystem::CreateScene("Grove");
	const Guid prefab = SceneSystem::SavePrefab(SceneSystem::CreateObject("Post", scene), Path("project://Assets/Post.prefab"));
	SceneSystem::Terminate();
	ASSERT_TRUE(prefab.IsValid());
	Stage(std::format(R"({{"_type": "TerrainTreeKind", "prefab": {{"_handle": true, "pointeeType": "PrefabAsset", "assetId": "{}"}}}})", prefab.ToString()));
	CookOps::CookClosure closure;
	str error;
	ASSERT_TRUE(CookOps::ComputeClosure(Roots(), closure, error)) << error;
	EXPECT_TRUE(std::binary_search(closure.assets.begin(), closure.assets.end(), prefab));
	Cook(TextureFamily::Desktop, "Content.slpak");
	Mount("Content.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	ASSERT_EQ(terrain->trees.size(), 1u);
	const PrefabAsset* packed = terrain->trees[0].prefab.Get();
	ASSERT_NE(packed, nullptr);
	EXPECT_EQ(packed->assetId, prefab);
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, PageIsOneStreamedRange) {
	Stage();
	Asset* tile = AssetDatabase::LoadAssetByGuid(_tiles[4]);
	ASSERT_NE(tile, nullptr);
	PakStringPool strings;
	CookOps::PakAssetSource source;
	str error;
	ASSERT_TRUE(CookOps::CookAsset(*tile, strings, source, error)) << error;
	AssetDatabase::UnloadAsset(tile);
	EXPECT_EQ(source.residency, PakResidency::Streamed);
	ASSERT_GE(source.descriptor.size(), sizeof(CookedTileHeader));
	CookedTileHeader header;
	std::memcpy(&header, source.descriptor.data(), sizeof(header));
	EXPECT_EQ(header.x, 1);
	EXPECT_EQ(header.z, 1);
	ASSERT_EQ(header.pageCount, 1u);
	ASSERT_EQ(source.descriptor.size(), sizeof(CookedTileHeader) + sizeof(CookedPageEntry));
	CookedPageEntry entry;
	std::memcpy(&entry, source.descriptor.data() + sizeof(header), sizeof(entry));
	EXPECT_EQ(entry.offset, 0u);
	EXPECT_EQ(entry.size, source.payload.size());
	CookedPageHead head;
	std::memcpy(&head, source.payload.data(), sizeof(head));
	EXPECT_EQ(entry.headSize, CookedHeadBytes(head));
	EXPECT_EQ(entry.size, entry.headSize + head.normalsSize + head.weightsSize + head.wideSize);
	EXPECT_EQ(head.normalsSize, PageTextureBytes(RHI::Format::BC5Unorm));
	EXPECT_EQ(head.weightsSize, PageTextureBytes(RHI::Format::BC7Unorm));
	EXPECT_NE(entry.flags & PAGE_FLAG_HOLES, 0u);
	EXPECT_EQ(entry.detailSize + entry.treeSize, 0u);

	Cook(TextureFamily::Desktop, "Content.slpak");
	Mount("Content.slpak");
	TerrainTileAsset* cooked = static_cast<TerrainTileAsset*>(AssetDatabase::LoadAssetByGuid(_tiles[4]));
	ASSERT_NE(cooked, nullptr);
	const std::shared_ptr<const CookedTile> pages = TileAssetAccess::GetCooked(*cooked);
	ASSERT_NE(pages, nullptr);
	EXPECT_NE(pages->payload.file, nullptr);
	EXPECT_TRUE(pages->payload.bytes.empty());
	EXPECT_EQ(pages->payload.size, entry.size);
	EXPECT_EQ(cooked->GetTileX(), 1);
	EXPECT_EQ(cooked->GetTileZ(), 1);
	AssetDatabase::UnloadAsset(cooked);
}

TEST_F(TerrainCookTest, FarPagesAreInTheTerrainsPayload) {
	Stage();
	Cook(TextureFamily::Desktop, "Content.slpak");
	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	TerrainTools::FarCache far(reader, Path((_root / "Expected.slterrainfar").generic_string()));
	ASSERT_TRUE(far.Update());
	Vector<PageKey> keys{GetMemoryResource(MemTag::Scene)};
	ListFarPages(reader.GetCoords(), _grid.tilePages, far.GetTopLevel(), keys);
	ASSERT_EQ(keys.size(), 4u);

	Mount("Content.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	const std::shared_ptr<const CookedTerrain> cooked = TerrainAssetAccess::GetCooked(*terrain);
	ASSERT_NE(cooked, nullptr);
	ASSERT_EQ(cooked->far.size(), keys.size());
	EXPECT_NE(cooked->payload.file, nullptr);
	CookedSource source(*terrain, cooked);
	u64 end = 0;
	for (size_t at = 0; at < keys.size(); ++at) {
		const CookedFarEntry& entry = cooked->far[at];
		EXPECT_EQ(PageKey(entry.x, entry.z, entry.level), keys[at]);
		EXPECT_EQ(entry.offset, end);
		end = entry.offset + entry.size;
		PageData expected;
		ASSERT_TRUE(far.Read(keys[at], expected));
		PageData read;
		ASSERT_TRUE(source.Read(keys[at], read));
		EXPECT_TRUE(SameHead(read, expected));
		EXPECT_LT(Compare(DecodeTop(cooked->formats.weights, read.weights), DecodeTop(RHI::Format::RGBA8Unorm, expected.weights), 4).mean, 1.5);
	}
	EXPECT_EQ(end, cooked->payload.size);
	EXPECT_EQ(source.GetLoadedTileCount(), 0u);
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, ClosureHasTilesAndLayers) {
	Stage();
	CookOps::CookClosure closure;
	str error;
	ASSERT_TRUE(CookOps::ComputeClosure(Roots(), closure, error)) << error;
	const auto has = [&](const Guid& guid) { return std::binary_search(closure.assets.begin(), closure.assets.end(), guid); };
	EXPECT_TRUE(has(_terrain));
	for (const Guid& tile : _tiles) {
		EXPECT_TRUE(has(tile));
	}
	for (const Guid& layer : _layers) {
		EXPECT_TRUE(has(layer));
	}
	EXPECT_FALSE(has(_texture));
	EXPECT_TRUE(has(TerrainMaterial));

	CookOps::PakWriteDesc desc;
	Vector<u8> package{GetMemoryResource(MemTag::Editor)};
	ASSERT_TRUE(CookOps::CookPackage(closure, desc, package, error)) << error;
	Buffer buffer(package.size(), MemTag::Editor);
	std::memcpy(buffer.data, package.data(), package.size());
	ASSERT_TRUE(FileSystem::WriteFile(Path((_root / "Content.slpak").generic_string()), buffer));
	Mount("Content.slpak");
	TerrainLayer* layer = static_cast<TerrainLayer*>(AssetDatabase::LoadAssetByGuid(_layers[1]));
	ASSERT_NE(layer, nullptr);
	EXPECT_FLOAT_EQ(layer->metallic, 0.1f);
	EXPECT_EQ(layer->surface, "Ground1");
	EXPECT_FALSE(layer->color.IsValid());
	const std::shared_ptr<const LayerPack> pack = LayerAccess::GetCooked(*layer);
	ASSERT_NE(pack, nullptr);
	EXPECT_EQ(pack->formats, DesktopLayerFormats());
	EXPECT_EQ(pack->side, 64u);
	EXPECT_EQ(pack->mips, 7u);
	EXPECT_EQ(pack->kinds[0].size(), LayerMipOffset(RHI::Format::BC7SRGB, 64, 7));
	EXPECT_EQ(pack->missing, 0b111u);
	AssetDatabase::UnloadAsset(layer);
}

TEST_F(TerrainCookTest, MobileFamilyHasASTCPages) {
	Stage();
	Cook(TextureFamily::Mobile, "Content.Mobile.slpak");
	Mount("Content.Mobile.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	const std::shared_ptr<const CookedTerrain> cooked = TerrainAssetAccess::GetCooked(*terrain);
	ASSERT_NE(cooked, nullptr);
	EXPECT_EQ(cooked->formats, PageFormatsFor(TextureFamily::Mobile));
	CookedSource source(*terrain, cooked);
	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	const PageKey key{2, 0, 0};
	PageData expected;
	Expected(reader, key, expected);
	PageData read;
	ASSERT_TRUE(source.Read(key, read));
	EXPECT_TRUE(SameHead(read, expected));
	ASSERT_EQ(read.normals.size(), PageTextureBytes(RHI::Format::ASTC4x4Unorm));
	EXPECT_EQ(read.normals.size(), 98912u);
	const Difference normals = Compare(DecodeTop(RHI::Format::ASTC4x4Unorm, read.normals), DecodeTop(RHI::Format::RGBA8Unorm, expected.normals), 2);
	EXPECT_LE(normals.largest, 24u);
	EXPECT_LT(normals.mean, 2.0);
	TerrainLayer* layer = static_cast<TerrainLayer*>(AssetDatabase::LoadAssetByGuid(_layers[0]));
	ASSERT_NE(layer, nullptr);
	const std::shared_ptr<const LayerPack> pack = LayerAccess::GetCooked(*layer);
	ASSERT_NE(pack, nullptr);
	EXPECT_EQ(pack->formats, MobileLayerFormats());
	EXPECT_EQ(pack->side, 128u);
	EXPECT_EQ(pack->missing, 0b110u);
	AssetDatabase::UnloadAsset(layer);
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, ServerReadsThePageHeadOnly) {
	Stage();
	Cook(TextureFamily::Desktop, "Content.slpak");
	Mount("Content.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	CookedSource source(*terrain, TerrainAssetAccess::GetCooked(*terrain));
	source.WantTextures(false);
	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	for (const PageKey key : {PageKey{1, 1, 0}, PageKey{0, 0, 1}}) {
		PageData expected;
		if (key.level == 0) {
			Expected(reader, key, expected);
		}
		PageData read;
		ASSERT_TRUE(source.Read(key, read));
		EXPECT_TRUE(read.normals.empty());
		EXPECT_TRUE(read.weights.empty());
		EXPECT_EQ(read.heights.size(), PAGE_SAMPLE_COUNT);
		if (key.level == 0) {
			EXPECT_TRUE(SameHead(read, expected));
			EXPECT_EQ(read.surface.size(), static_cast<size_t>(PAGE_CELLS) * PAGE_CELLS);
		}
	}
	source.WantTextures(true);
	PageData full;
	ASSERT_TRUE(source.Read(PageKey{1, 1, 0}, full));
	EXPECT_EQ(full.normals.size(), PageTextureBytes(RHI::Format::BC5Unorm));
	AssetDatabase::UnloadAsset(terrain);
}

TEST_F(TerrainCookTest, SecondCookReadsTheLibrary) {
	Stage();
	const TerrainTools::EncodeCounters before = TerrainTools::GetEncodeCounters();
	Cook(TextureFamily::Desktop, "First.slpak");
	const TerrainTools::EncodeCounters first = TerrainTools::GetEncodeCounters();
	EXPECT_EQ(first.tilesEncoded - before.tilesEncoded, static_cast<u32>(SIDE * SIDE));
	EXPECT_EQ(first.farEncoded - before.farEncoded, 4u);
	Cook(TextureFamily::Desktop, "Second.slpak");
	const TerrainTools::EncodeCounters second = TerrainTools::GetEncodeCounters();
	EXPECT_EQ(second.tilesEncoded, first.tilesEncoded);
	EXPECT_EQ(second.farEncoded, first.farEncoded);
	EXPECT_GE(second.tilesCached - first.tilesCached, static_cast<u32>(SIDE * SIDE));
	EXPECT_EQ(second.farCached - first.farCached, 8u);
	const auto bytes = [&](const char* name) { return FileSystem::ReadFile(Path((_root / name).generic_string()), MemTag::Scene); };
	const Buffer one = bytes("First.slpak");
	const Buffer two = bytes("Second.slpak");
	ASSERT_EQ(one.size, two.size);
	EXPECT_EQ(std::memcmp(one.data, two.data, one.size), 0);

	TerrainTools::TileData tile;
	FillModelTile(tile, _grid, 2, 2, true);
	str error;
	ASSERT_TRUE(TerrainTools::SaveTile(_files.back().path, tile, error)) << error;
	Cook(TextureFamily::Desktop, "Third.slpak");
	const TerrainTools::EncodeCounters third = TerrainTools::GetEncodeCounters();
	EXPECT_EQ(third.tilesEncoded - second.tilesEncoded, 4u);
	EXPECT_EQ(third.farEncoded - second.farEncoded, 4u);

	Mount("Third.slpak");
	TerrainAsset* terrain = LoadTerrain();
	ASSERT_NE(terrain, nullptr);
	CookedSource source(*terrain, TerrainAssetAccess::GetCooked(*terrain));
	TerrainTools::TileReader reader(_grid, _files, TerrainTools::DECODED_TILES);
	for (const PageKey key : {PageKey{2, 2, 0}, PageKey{1, 1, 0}}) {
		PageData expected;
		Expected(reader, key, expected);
		PageData read;
		ASSERT_TRUE(source.Read(key, read));
		EXPECT_TRUE(SameHead(read, expected)) << key.x << " " << key.z;
	}
	AssetDatabase::UnloadAsset(terrain);
}

#endif
