#pragma once

#include "Shalltear/Core/Graphics/RHITypes.h"

#include <span>

namespace Shalltear::RHI {

	struct TextureFeatures {
		bool cubeArray = true;
		bool compressionBC = true;
		bool compressionASTC = true;
		const char* cubeArrayName = "";
		const char* compressionBCName = "";
		const char* compressionASTCName = "";
	};

	struct TextureShape {
		TextureDimension dimension = TextureDimension::Texture2D;
		u32 arrayLayers = 1;
		u32 depth = 1;
		u32 samples = 1;
	};

	struct TextureFacts {
		Vec2I size{};
		Format format = Format::Unknown;
		u32 mipLevels = 1;
		u32 arrayLayers = 1;
		u32 depth = 1;
	};

	const char* DebugNameOf(const char* debugName);

	bool ResolveTextureShape(const TextureDesc& desc, const TextureFeatures& features, TextureShape& out);

	bool CheckBufferDesc(const BufferDesc& desc);
	bool CheckGraphicsPipelineDesc(const GraphicsPipelineDesc& desc);
	bool CheckComputePipelineDesc(const ComputePipelineDesc& desc);

	u64 TextureLevelBytes(const TextureFacts& texture, u32 mipLevel);
	bool CheckUploadBuffer(u64 bufferSize, MemoryAccess access, std::span<const u8> data, u64 offset);
	bool CheckUploadTexture(const TextureFacts& texture, std::span<const u8> data, u32 mipLevel, u32 layer);
	bool CheckUploadTextureRegion(const TextureFacts& texture, std::span<const u8> data, RectI region, u32 mipLevel, u32 layer);
	bool CheckReadbackTexture(const TextureFacts& texture, std::span<u8> out, u32 mipLevel, u32 layer);
	bool CheckReadbackBuffer(u64 bufferSize, BufferUsage usage, std::span<u8> out, u64 offset);

} // namespace Shalltear::RHI
