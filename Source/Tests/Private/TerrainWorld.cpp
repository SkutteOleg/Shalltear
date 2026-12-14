#include "TestsPCH.h"

#include "TerrainFixtures.h"
#include "TestHelperProcess.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

int Shalltear::TestHelpers::WriteTerrainWorld(const char* folder, const char* tilesSide) {
	const int side = tilesSide ? std::atoi(tilesSide) : 0;
	if (!folder || side < 2 || side % 2 != 0) {
		std::fprintf(stderr, "usage: %s <folder> <even number of tiles a side>\n", TERRAIN_WORLD_FLAG);
		return 2;
	}
	str error;
	if (!TerrainTest::WriteModelTiles(std::filesystem::path(folder), TerrainTest::ModelGrid(1), side / 2, error)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 1;
	}
	std::printf("%d tiles of 256 cells written to %s\n", side * side, folder);
	return 0;
}
