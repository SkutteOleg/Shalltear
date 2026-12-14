#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainEditing.h"

#include <cstring>
#include <span>

using namespace Shalltear;

namespace {

	class LoadedTerrain {
	public:
		explicit LoadedTerrain(const char* path) {
			_asset = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(path)));
		}

		~LoadedTerrain() {
			if (_asset) {
				AssetDatabase::UnloadAsset(_asset);
			}
		}

		LoadedTerrain(const LoadedTerrain&) = delete;
		LoadedTerrain& operator=(const LoadedTerrain&) = delete;

		Handle<TerrainAsset> Get() const {
			const bool fits = _asset && TypeRegistry::IsDerivedFrom(_asset->GetType(), TerrainAsset::GetReflectType());
			return fits ? Handle<TerrainAsset>(static_cast<TerrainAsset*>(_asset)) : Handle<TerrainAsset>{};
		}
	private:
		Asset* _asset = nullptr;
	};

	size_t CountOf(i32 width, i32 height) {
		return width > 0 && height > 0 ? static_cast<size_t>(width) * static_cast<size_t>(height) : 0;
	}

	template <typename T>
	bool CopyOut(const Vector<T>& values, i32 width, i32 height, T* out) {
		if (values.size() != CountOf(width, height)) {
			return false;
		}
		std::memcpy(out, values.data(), values.size() * sizeof(T));
		return true;
	}

} // anonymous namespace

extern "C" SLT_API_EXPORT bool TerrainScriptModuleGetHeights(const char* terrain, i32 x, i32 z, i32 width, i32 height, f32* out) {
	LoadedTerrain loaded(terrain);
	Vector<f32> meters;
	return TerrainEditing::GetHeights(loaded.Get(), RectI(x, z, width, height), meters) && CopyOut(meters, width, height, out);
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleSetHeights(const char* terrain, i32 x, i32 z, i32 width, i32 height, const f32* meters) {
	LoadedTerrain loaded(terrain);
	return TerrainEditing::SetHeights(loaded.Get(), RectI(x, z, width, height), std::span<const f32>(meters, CountOf(width, height)));
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleGetWeights(const char* terrain, u32 layer, i32 x, i32 z, i32 width, i32 height, u8* out) {
	LoadedTerrain loaded(terrain);
	Vector<u8> weights;
	return TerrainEditing::GetWeights(loaded.Get(), layer, RectI(x, z, width, height), weights) && CopyOut(weights, width, height, out);
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleSetWeights(const char* terrain, u32 layer, i32 x, i32 z, i32 width, i32 height, const u8* weights) {
	LoadedTerrain loaded(terrain);
	return TerrainEditing::SetWeights(loaded.Get(), layer, RectI(x, z, width, height), std::span<const u8>(weights, CountOf(width, height)));
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleGetHoles(const char* terrain, i32 x, i32 z, i32 width, i32 height, u8* out) {
	LoadedTerrain loaded(terrain);
	Vector<u8> holes;
	return TerrainEditing::GetHoles(loaded.Get(), RectI(x, z, width, height), holes) && CopyOut(holes, width, height, out);
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleSetHoles(const char* terrain, i32 x, i32 z, i32 width, i32 height, const u8* holes) {
	LoadedTerrain loaded(terrain);
	return TerrainEditing::SetHoles(loaded.Get(), RectI(x, z, width, height), std::span<const u8>(holes, CountOf(width, height)));
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleGetDetailDensity(const char* terrain, u32 detail, i32 x, i32 z, i32 width, i32 height, u8* out) {
	LoadedTerrain loaded(terrain);
	Vector<u8> density;
	return TerrainEditing::GetDetailDensity(loaded.Get(), detail, RectI(x, z, width, height), density) && CopyOut(density, width, height, out);
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleSetDetailDensity(const char* terrain, u32 detail, i32 x, i32 z, i32 width, i32 height, const u8* density) {
	LoadedTerrain loaded(terrain);
	return TerrainEditing::SetDetailDensity(loaded.Get(), detail, RectI(x, z, width, height), std::span<const u8>(density, CountOf(width, height)));
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleAddGrass(const char* terrain, const char* texture) {
	LoadedTerrain loaded(terrain);
	TerrainAsset* asset = loaded.Get().Get();
	Asset* found = AssetDatabase::LoadAssetByGuid(AssetDatabase::LookupGuid(Path(texture)));
	if (!asset || !found || found->GetAssetTypeId() != StringHash("TextureAsset")) {
		return false;
	}
	TerrainDetail grass;
	grass.texture = Handle<TextureAsset>(static_cast<TextureAsset*>(found));
	asset->details.push_back(grass);
	return true;
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleAddTile(const char* terrain, i32 x, i32 z) {
	LoadedTerrain loaded(terrain);
	return TerrainEditing::AddTile(loaded.Get(), x, z);
}

extern "C" SLT_API_EXPORT bool TerrainScriptModuleRemoveTile(const char* terrain, i32 x, i32 z) {
	LoadedTerrain loaded(terrain);
	return TerrainEditing::RemoveTile(loaded.Get(), x, z);
}

extern "C" SLT_API_EXPORT void TerrainScriptModuleBeginEdit(const char* label) {
	TerrainEditing::BeginEdit(label);
}

extern "C" SLT_API_EXPORT void TerrainScriptModuleEndEdit() {
	TerrainEditing::EndEdit();
}

SLT_IMPLEMENT_MODULE(TerrainScriptModule)
