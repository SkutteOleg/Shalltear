#pragma once

#include "Shalltear/Core/Asset/DataAsset.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/AnimationCurve.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Types.h"

#include "Edit/TerrainStroke.h"

namespace Shalltear::TerrainEditor {

	class TerrainBrush final : public DataAsset {
	public:
		SLT_REFLECT_CLASS(TerrainBrush)
		SLT_REFLECT_PARENT(DataAsset)
		SLT_REFLECT_FIELD(mask, SLT_TOOLTIP("Texture read through its red channel (none for a disc)."))
		SLT_REFLECT_SUBOBJECT(falloff, SLT_TOOLTIP("Strength from the center (0) to the edge (1), times the mask."))
		SLT_REFLECT_FIELD(radiusScale, SLT_RANGE(0.05f, 4.0f), SLT_TOOLTIP("Mask's size in the brush's circle."))
		SLT_REFLECT_FIELD(remapMin, SLT_RANGE(0.0f, 1.0f), SLT_TOOLTIP("Mask value read as 0."))
		SLT_REFLECT_FIELD(remapMax, SLT_RANGE(0.0f, 1.0f), SLT_TOOLTIP("Mask value read as 1."))
		SLT_REFLECT_FIELD(invert, SLT_TOOLTIP("Mask read as 1 minus its value."))
		SLT_REFLECT_FIELD(spacing, SLT_RANGE(0.01f, 2.0f), SLT_TOOLTIP("Path between 2 dabs as a part of the radius."))
		SLT_REFLECT_FIELD(rotation, SLT_RANGE(0.0f, 360.0f), SLT_TOOLTIP("Mask's angle in degrees."))
		SLT_REFLECT_FIELD(randomRotation, SLT_TOOLTIP("New angle for each dab."))
		SLT_REFLECT_FIELD(followPath, SLT_TOOLTIP("Mask turned along the stroke."))
		SLT_CREATE_ASSET_MENU("Terrain/Terrain Brush", ".slterrainbrush")
		SLT_END_REFLECT()

		Handle<TextureAsset> mask;
		AnimationCurve falloff{{Keyframe{.time = 0.0f, .value = 1.0f}, Keyframe{.time = 1.0f, .value = 0.0f}}, GetMemoryResource(MemTag::Asset)};
		f32 radiusScale = 1.0f;
		f32 remapMin = 0.0f;
		f32 remapMax = 1.0f;
		bool invert = false;
		f32 spacing = 0.25f;
		f32 rotation = 0.0f;
		bool randomRotation = false;
		bool followPath = false;
	};

	// spans point into itself, never copied
	struct LoadedBrush {
		LoadedBrush() = default;
		LoadedBrush(const LoadedBrush&) = delete;
		LoadedBrush& operator=(const LoadedBrush&) = delete;

		Guid asset;
		Vector<u8> mask{GetMemoryResource(MemTag::Editor)};
		u32 maskSide = 0;
		AnimationCurve falloff{GetMemoryResource(MemTag::Editor)};
		TerrainTools::StrokeBrush stroke;
	};

	void LoadBrush(const TerrainBrush* brush, LoadedBrush& out);

	void RegisterBrushes(const void* owner);

} // namespace Shalltear::TerrainEditor
