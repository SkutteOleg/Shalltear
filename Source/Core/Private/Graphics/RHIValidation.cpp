#include "Graphics/RHIValidation.h"

#include "Shalltear/Core/Log.h"

#include <algorithm>

namespace Shalltear::RHI {

	const char* DebugNameOf(const char* debugName) {
		return debugName ? debugName : "<unnamed>";
	}

	bool ResolveTextureShape(const TextureDesc& desc, const TextureFeatures& features, TextureShape& out) {
		const char* name = DebugNameOf(desc.debugName);
		if (desc.size.x <= 0 || desc.size.y <= 0 || desc.format == Format::Unknown) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource: invalid desc ('{}')", name);
			return false;
		}

		const TextureDimension dimension = ResolveTextureDimension(desc);
		if (desc.dimension) {
			const char* contradiction = nullptr;
			if (desc.cube && dimension != TextureDimension::Cube && dimension != TextureDimension::CubeArray) {
				contradiction = "its cube flag";
			} else if (desc.cubeArray && dimension != TextureDimension::CubeArray) {
				contradiction = "its cube-array flag";
			} else if (desc.depth > 1 && dimension != TextureDimension::Texture3D) {
				contradiction = "its depth";
			} else if (desc.arrayLayers > 1 && (dimension == TextureDimension::Texture2D || dimension == TextureDimension::Texture3D)) {
				contradiction = "its layers";
			}
			if (contradiction) {
				SLT_LOG_ERROR("Graphics", "CreateTextureResource: a {} texture contradicts {} ('{}')", TextureDimensionName(dimension), contradiction,
							  name);
				return false;
			}
		}
		const bool cube = dimension == TextureDimension::Cube || dimension == TextureDimension::CubeArray;
		const bool volume = dimension == TextureDimension::Texture3D;
		if (desc.depth > 1 && !volume) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource: a volume (depth {}) can't combine with layers or a cube ('{}')", desc.depth, name);
			return false;
		}

		const bool cubeArray = dimension == TextureDimension::CubeArray;
		u32 arrayLayers = cube ? (cubeArray ? std::max(6u, desc.arrayLayers) : 6) : std::max(1u, desc.arrayLayers);
		if (cubeArray && arrayLayers % 6 != 0) {
			const u32 rounded = ((arrayLayers + 5) / 6) * 6;
			SLT_LOG_WARN("Graphics", "CreateTextureResource: cube array layers should be a multiple of 6, not {} (using {} for '{}')",
						 desc.arrayLayers, rounded, name);
			arrayLayers = rounded;
		}
		if (!cubeArray && cube && desc.arrayLayers > 1 && desc.arrayLayers != 6) {
			SLT_LOG_WARN("Graphics", "CreateTextureResource: a cube has 6 layers, not {} ('{}')", desc.arrayLayers, name);
		}
		if (cubeArray && !features.cubeArray) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource: the adapter has no {} ('{}')", features.cubeArrayName, name);
			return false;
		}
		const u32 depth = std::max(1u, desc.depth);
		if (volume) {
			const char* refusal = nullptr;
			if (arrayLayers > 1) {
				refusal = "layers or a cube";
			} else if (desc.samples > 1) {
				refusal = "multisampling";
			} else if (desc.mipLevels > 1) {
				refusal = "mip levels";
			} else if (HasFlag(desc.usage, TextureUsage::RenderTarget) || HasFlag(desc.usage, TextureUsage::DepthStencil)) {
				refusal = "being an attachment";
			}
			if (refusal) {
				SLT_LOG_ERROR("Graphics", "CreateTextureResource: a volume (depth {}) can't combine with {} ('{}')", depth, refusal, name);
				return false;
			}
		}

		if (IsBlockCompressed(desc.format)) {
			const char* missing = nullptr;
			const char* refusal = nullptr;
			if (!IsASTC(desc.format) && !features.compressionBC) {
				missing = features.compressionBCName;
			} else if (IsASTC(desc.format) && !features.compressionASTC) {
				missing = features.compressionASTCName;
			} else if (HasFlag(desc.usage, TextureUsage::RenderTarget) || HasFlag(desc.usage, TextureUsage::DepthStencil)) {
				refusal = "being an attachment";
			} else if (desc.samples > 1) {
				refusal = "multisampling";
			} else if (volume) {
				refusal = "a volume";
			}
			if (missing) {
				SLT_LOG_ERROR("Graphics", "CreateTextureResource: a block-compressed texture can't combine with an adapter without {} ('{}')",
							  missing, name);
				return false;
			}
			if (refusal) {
				SLT_LOG_ERROR("Graphics", "CreateTextureResource: a block-compressed texture can't combine with {} ('{}')", refusal, name);
				return false;
			}
		}

		const u32 samples = std::max(1u, desc.samples);
		if (samples > 1 && (desc.mipLevels > 1 || arrayLayers > 1)) {
			SLT_LOG_ERROR("Graphics", "CreateTextureResource: {}x multisampling needs 1 mip and 1 layer ('{}')", samples, name);
			return false;
		}

		out.dimension = dimension;
		out.arrayLayers = arrayLayers;
		out.depth = depth;
		out.samples = samples;
		return true;
	}

	bool CheckBufferDesc(const BufferDesc& desc) {
		if (desc.size == 0) {
			SLT_LOG_ERROR("Graphics", "CreateBufferResource: 0 size ('{}')", DebugNameOf(desc.debugName));
			return false;
		}
		return true;
	}

	bool CheckGraphicsPipelineDesc(const GraphicsPipelineDesc& desc) {
		if (desc.vertexCode.empty()) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: missing the vertex stage ('{}')", DebugNameOf(desc.debugName));
			return false;
		}
		if (desc.pixelCode.empty() && desc.colorFormatCount > 0) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: a pipeline with color attachments needs a px stage ('{}')", DebugNameOf(desc.debugName));
			return false;
		}
		if (desc.pushConstantSize > 128) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: push constants {} B exceed the 128 B budget", desc.pushConstantSize);
			return false;
		}
		if (desc.pixelConstants.size() > MAX_SPECIALIZATION_CONSTANTS) {
			SLT_LOG_ERROR("Graphics", "CreateGraphicsPipeline: {} specialization constants exceed {} allowed", desc.pixelConstants.size(),
						  MAX_SPECIALIZATION_CONSTANTS);
			return false;
		}
		return true;
	}

	bool CheckComputePipelineDesc(const ComputePipelineDesc& desc) {
		if (desc.code.empty()) {
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: no kernel stage ('{}')", DebugNameOf(desc.debugName));
			return false;
		}
		if (desc.pushConstantSize > 128) {
			SLT_LOG_ERROR("Graphics", "CreateComputePipeline: push constants {} B exceed the 128 B budget", desc.pushConstantSize);
			return false;
		}
		return true;
	}

	u64 TextureLevelBytes(const TextureFacts& texture, u32 mipLevel) {
		const i32 width = std::max(1, texture.size.x >> mipLevel);
		const i32 height = std::max(1, texture.size.y >> mipLevel);
		return FormatLevelBytes(texture.format, Vec2I(width, height)) * texture.depth;
	}

	bool CheckUploadBuffer(u64 bufferSize, MemoryAccess access, std::span<const u8> data, u64 offset) {
		if (offset + data.size() > bufferSize) {
			SLT_LOG_ERROR("Graphics", "UploadBuffer: range {}..{} exceeds buffer size {}", offset, offset + data.size(), bufferSize);
			return false;
		}
		const bool tail = data.size() % 4 != 0;
		if (access == MemoryAccess::GPUOnly && (offset % 4 != 0 || (tail && offset + data.size() != bufferSize))) {
			SLT_LOG_ERROR("Graphics", "UploadBuffer: {} bytes at {} aren't whole 4-byte words (WebGPU writes words)", data.size(), offset);
			return false;
		}
		return true;
	}

	bool CheckUploadTexture(const TextureFacts& texture, std::span<const u8> data, u32 mipLevel, u32 layer) {
		if (mipLevel >= texture.mipLevels) {
			SLT_LOG_ERROR("Graphics", "UploadTexture: mip {} out of range ({})", mipLevel, texture.mipLevels);
			return false;
		}
		if (layer >= texture.arrayLayers) {
			SLT_LOG_ERROR("Graphics", "UploadTexture: layer {} out of range ({})", layer, texture.arrayLayers);
			return false;
		}
		const u64 expected = TextureLevelBytes(texture, mipLevel);
		if (data.size() != expected) {
			SLT_LOG_ERROR("Graphics", "UploadTexture: {} bytes provided, mip {} expects {}", data.size(), mipLevel, expected);
			return false;
		}
		return true;
	}

	bool CheckUploadTextureRegion(const TextureFacts& texture, std::span<const u8> data, RectI region, u32 mipLevel, u32 layer) {
		if (mipLevel >= texture.mipLevels) {
			SLT_LOG_ERROR("Graphics", "UploadTextureRegion: mip {} out of range ({})", mipLevel, texture.mipLevels);
			return false;
		}
		if (layer >= texture.arrayLayers) {
			SLT_LOG_ERROR("Graphics", "UploadTextureRegion: layer {} out of range ({})", layer, texture.arrayLayers);
			return false;
		}
		if (texture.depth > 1) {
			SLT_LOG_ERROR("Graphics", "UploadTextureRegion: the target is a volume (depth {}, a rect can't address it)", texture.depth);
			return false;
		}
		if (IsBlockCompressed(texture.format)) {
			SLT_LOG_ERROR("Graphics", "UploadTextureRegion: the target is block-compressed (upload a whole level at a time)");
			return false;
		}
		const i32 mipWidth = std::max(1, texture.size.x >> mipLevel);
		const i32 mipHeight = std::max(1, texture.size.y >> mipLevel);
		if (region.size.x <= 0 || region.size.y <= 0 || region.position.x < 0 || region.position.y < 0 ||
			region.position.x + region.size.x > mipWidth || region.position.y + region.size.y > mipHeight) {
			SLT_LOG_ERROR("Graphics", "UploadTextureRegion: region {}x{}+{}+{} exceeds mip {} ({}x{})", region.size.x, region.size.y, region.position.x,
						  region.position.y, mipLevel, mipWidth, mipHeight);
			return false;
		}
		const u64 expected = FormatLevelBytes(texture.format, region.size);
		if (data.size() != expected) {
			SLT_LOG_ERROR("Graphics", "UploadTextureRegion: {} bytes provided, region expects {}", data.size(), expected);
			return false;
		}
		return true;
	}

	bool CheckReadbackTexture(const TextureFacts& texture, std::span<u8> out, u32 mipLevel, u32 layer) {
		if (mipLevel >= texture.mipLevels) {
			SLT_LOG_ERROR("Graphics", "ReadbackTexture: mip {} out of range ({})", mipLevel, texture.mipLevels);
			return false;
		}
		if (layer >= texture.arrayLayers) {
			SLT_LOG_ERROR("Graphics", "ReadbackTexture: layer {} out of range ({})", layer, texture.arrayLayers);
			return false;
		}
		const u64 expected = TextureLevelBytes(texture, mipLevel);
		if (out.size() < expected) {
			SLT_LOG_ERROR("Graphics", "ReadbackTexture: {} bytes provided, need {}", out.size(), expected);
			return false;
		}
		return true;
	}

	bool CheckReadbackBuffer(u64 bufferSize, BufferUsage usage, std::span<u8> out, u64 offset) {
		if (out.empty()) {
			return false;
		}
		if (offset + out.size() > bufferSize) {
			SLT_LOG_ERROR("Graphics", "ReadbackBuffer: {} bytes at {} run past a {}-byte buffer", out.size(), offset, bufferSize);
			return false;
		}
		if (!HasFlag(usage, BufferUsage::TransferSrc)) {
			SLT_LOG_ERROR("Graphics", "ReadbackBuffer: the buffer wasn't created with TransferSrc usage");
			return false;
		}
		return true;
	}

} // namespace Shalltear::RHI
