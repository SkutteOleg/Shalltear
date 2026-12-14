#include "Shalltear/Terrain/Terrain.h"

namespace Shalltear {

	Terrain::~Terrain() = default;

	void Terrain::SetAsset(const Handle<TerrainAsset>& asset) {
		_asset = asset;
	}

	void Terrain::Declare(ProceduralPlan& plan) {
		(void)plan;
	}

	void Terrain::Record(ProceduralContext& context) {
		(void)context;
	}

} // namespace Shalltear
