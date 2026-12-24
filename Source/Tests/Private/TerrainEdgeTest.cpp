#include "TestsPCH.h"

#include "TerrainFixtures.h"

#include "Sources/EditorSource.h"

#include <filesystem>
#include <memory>

using namespace Shalltear;
using namespace Shalltear::TerrainTools;
using namespace TerrainTest;

namespace {

	using TerrainImpl::PageKey;

	class TerrainEdgeTest : public ::testing::Test {
	protected:
		void TearDown() override {
			_source.reset();
			if (!_folder.empty()) {
				std::filesystem::remove_all(_folder);
			}
		}

		void Open(const char* name, u32 tilePages, i32 countX, i32 countZ) {
			_folder = MakeTerrainScratch(name);
			_grid = ModelGrid(tilePages);
			const Vector<TileFile> files = WriteTileFiles(_folder, _grid, 0, 0, countX, countZ);
			ASSERT_EQ(files.size(), static_cast<size_t>(countX * countZ));
			_source = std::make_unique<EditorSource>(_grid, files, Path((_folder / "terrain.slterrainfar").generic_string()));
			ASSERT_TRUE(_source->IsReady());
		}

		TerrainImpl::PageData Read(PageKey key) {
			TerrainImpl::PageData page;
			EXPECT_TRUE(_source->Read(key, page)) << "page " << key.x << ", " << key.z << " of level " << static_cast<u32>(key.level);
			return page;
		}

		static u32 ExpectSameAtOverlap(const TerrainImpl::PageData& a, const TerrainImpl::PageData& b, i32 dx, i32 dz) {
			u32 compared = 0;
			for (u32 mip = 0; mip <= 3; ++mip) {
				const i32 step = 1 << mip;
				const i32 side = static_cast<i32>(TerrainImpl::PageMipSide(mip));
				const u8* first = a.normals.data() + TerrainImpl::PageMipOffset(mip);
				const u8* second = b.normals.data() + TerrainImpl::PageMipOffset(mip);
				for (i32 j = 0; j < side; ++j) {
					for (i32 i = 0; i < side; ++i) {
						const i32 bi = i - static_cast<i32>(TerrainImpl::PAGE_CELLS) * dx / step;
						const i32 bj = j - static_cast<i32>(TerrainImpl::PAGE_CELLS) * dz / step;
						if (bi < 0 || bi >= side || bj < 0 || bj >= side) {
							continue;
						}
						const u8* left = first + (static_cast<size_t>(j) * side + i) * 4;
						const u8* right = second + (static_cast<size_t>(bj) * side + bi) * 4;
						EXPECT_TRUE(left[0] == right[0] && left[1] == right[1])
							<< "mip " << mip << " texel " << i << ", " << j << ": " << static_cast<u32>(left[0]) << " " << static_cast<u32>(left[1]) << " -> "
							<< static_cast<u32>(right[0]) << " " << static_cast<u32>(right[1]);
						if (left[0] != right[0] || left[1] != right[1]) {
							return compared;
						}
						++compared;
					}
				}
			}
			return compared;
		}

		std::filesystem::path _folder;
		TerrainImpl::TerrainGrid _grid;
		std::unique_ptr<EditorSource> _source;
	};

} // anonymous namespace

TEST_F(TerrainEdgeTest, PageTexturesAgreeAtEdges) {
	Open("edge_pages", 4, 1, 1);
	const TerrainImpl::PageData center = Read(PageKey{1, 1, 0});
	EXPECT_GT(ExpectSameAtOverlap(center, Read(PageKey{2, 1, 0}), 1, 0), 0u);
	EXPECT_GT(ExpectSameAtOverlap(center, Read(PageKey{1, 2, 0}), 0, 1), 0u);
	EXPECT_GT(ExpectSameAtOverlap(center, Read(PageKey{2, 2, 0}), 1, 1), 0u);
	EXPECT_GT(ExpectSameAtOverlap(Read(PageKey{0, 0, 1}), Read(PageKey{1, 0, 1}), 1, 0), 0u);
}

TEST_F(TerrainEdgeTest, TileTexturesAgreeAtEdges) {
	Open("edge_tiles", 1, 8, 4);
	EXPECT_GT(ExpectSameAtOverlap(Read(PageKey{3, 1, 0}), Read(PageKey{4, 1, 0}), 1, 0), 0u);
	EXPECT_GT(ExpectSameAtOverlap(Read(PageKey{3, 1, 0}), Read(PageKey{3, 2, 0}), 0, 1), 0u);
	EXPECT_GT(ExpectSameAtOverlap(Read(PageKey{1, 0, 1}), Read(PageKey{2, 0, 1}), 1, 0), 0u);
	EXPECT_GT(ExpectSameAtOverlap(Read(PageKey{1, 0, 1}), Read(PageKey{1, 1, 1}), 0, 1), 0u);
	EXPECT_GT(ExpectSameAtOverlap(Read(PageKey{0, 0, 2}), Read(PageKey{1, 0, 2}), 1, 0), 0u);
}
