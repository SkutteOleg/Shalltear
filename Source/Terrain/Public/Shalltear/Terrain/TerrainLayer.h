#pragma once

#include "Shalltear/Core/Asset/DataAsset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/MathReflect.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Reflection/Reflect.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Terrain/TerrainAPI.h"

#include <memory>

namespace Shalltear {

	namespace TerrainImpl {
		struct LayerAccess;
		struct LayerPack;
	} // namespace TerrainImpl

	class SHALLTEAR_TERRAIN_API TerrainLayer : public DataAsset {
	public:
		SLT_REFLECT_CLASS(TerrainLayer)
		SLT_REFLECT_PARENT(DataAsset)
		SLT_CREATE_ASSET_MENU("Terrain/Terrain Layer", ".slterrainlayer")
		SLT_REFLECT_FIELD(color)
		SLT_REFLECT_FIELD(normal)
		SLT_REFLECT_FIELD(mask)
		SLT_REFLECT_FIELD(tint)
		SLT_REFLECT_FIELD(normalScale, SLT_RANGE(0.0f, 4.0f))
		SLT_REFLECT_FIELD(metallic, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(smoothness, SLT_RANGE(0.0f, 1.0f))
		SLT_REFLECT_FIELD(size)
		SLT_REFLECT_FIELD(offset)
		SLT_REFLECT_FIELD(triplanar)
		SLT_REFLECT_FIELD(heightBias, SLT_RANGE(-1.0f, 1.0f))
		SLT_REFLECT_FIELD(surface)
		SLT_END_REFLECT()

		TerrainLayer() = default;
		~TerrainLayer() override;

		Handle<TextureAsset> color;
		Handle<TextureAsset> normal;
		// R metallic, G occlusion, B height, A smoothness
		Handle<TextureAsset> mask;

		Color tint = Color::White();
		f32 normalScale = 1.0f;
		f32 metallic = 0.0f;
		f32 smoothness = 0.5f;

		// meters per texture repeat
		Vec2 size{2.0f, 2.0f};
		Vec2 offset{};

		bool triplanar = false;
		f32 heightBias = 0.0f;

		str surface;

		bool Cook(CookWriter& descriptor, CookWriter& payload) const override;
		bool LoadCooked(CookReader& descriptor, CookReader& payload) override;
		bool CookImportState(CookWriter& importState) const override;
	private:
		friend struct TerrainImpl::LayerAccess;

		std::shared_ptr<const TerrainImpl::LayerPack> _cooked;
	};

} // namespace Shalltear
