#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {
	class TerrainLayer;
	class TextureAsset;
} // namespace Shalltear

namespace Shalltear::TerrainImpl {

	enum class LayerKind : u8 {
		Color = 0,
		Normal,
		Mask,
		Count
	};

	struct LayerFormats {
		RHI::Format kinds[static_cast<u32>(LayerKind::Count)] = {RHI::Format::RGBA8SRGB, RHI::Format::RGBA8Unorm, RHI::Format::RGBA8Unorm};

		RHI::Format Of(LayerKind kind) const { return kinds[static_cast<u32>(kind)]; }
		bool operator==(const LayerFormats&) const = default;
	};

	LayerFormats DesktopLayerFormats();
	LayerFormats MobileLayerFormats();
	LayerFormats PlainLayerFormats();

	LayerFormats LayerFormatsFor(RHI::Format colorFormat);

	struct LayerSource {
		bool present = false;
		RHI::Format format = RHI::Format::Unknown;
		Vec2I size{};
		u32 mips = 0;
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	};

	struct LayerInputs {
		LayerSource kinds[static_cast<u32>(LayerKind::Count)];
		f32 metallic = 0.0f;
		f32 smoothness = 0.5f;
	};

	struct LayerPack {
		u32 side = 0;
		u32 mips = 0;
		LayerFormats formats;
		// per kind: mip 0 1st, texels in format's layout
		Vector<u8> kinds[static_cast<u32>(LayerKind::Count)] = {Vector<u8>{GetMemoryResource(MemTag::Graphics)},
																Vector<u8>{GetMemoryResource(MemTag::Graphics)},
																Vector<u8>{GetMemoryResource(MemTag::Graphics)}};
		// linear color, then smoothness from the mask
		Vec4 average{1.0f, 1.0f, 1.0f, 1.0f};
		// bit 1 << LayerKind per kind without a texture
		u8 missing = 0;
	};

	void GatherLayerInputs(const TerrainLayer& layer, LayerInputs& out);
	void GatherTextureInputs(const TextureAsset* const textures[3], f32 metallic, f32 smoothness, LayerInputs& out);

	u32 LayerMipCount(u32 side);
	// project's Layer Texture Size, as a power of 2
	u32 LayerSideFor(bool mobile);

	bool BuildLayerPack(const LayerInputs& inputs, u32 side, const LayerFormats& formats, LayerPack& out, str& outError);

	u64 LayerMipOffset(RHI::Format format, u32 side, u32 mip);

} // namespace Shalltear::TerrainImpl
