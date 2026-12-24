#pragma once

#include "Graphics/CommandAudit.h"
#include "Graphics/DeviceLossPolicy.h"
#include "Graphics/PipelineBindings.h"
#include "Graphics/PresentPolicy.h"
#include "Graphics/RHIBackend.h"
#include "Graphics/RHIResourcePool.h"

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Log.h"

#include <TargetConditionals.h>

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace Shalltear::RHI {

	inline constexpr u32 MAX_TRANSIENT_BINDING_INDEX = 256;
	inline constexpr u32 PUSH_CONSTANT_BUFFER_INDEX = 4;

	inline constexpr u32 TABLE_BINDING_COUNT = 4;
	inline constexpr u32 TABLE_SAMPLERS_COUNT = 256;
	inline constexpr u32 TABLE_TEXTURES_2D_COUNT = 4096;
	inline constexpr u32 TABLE_TEXTURES_CUBE_COUNT = 256;
	inline constexpr u32 TABLE_TEXTURES_3D_COUNT = 256;
	inline constexpr u32 TABLE_CAPACITIES[TABLE_BINDING_COUNT] = {
		TABLE_SAMPLERS_COUNT,
		TABLE_TEXTURES_2D_COUNT,
		TABLE_TEXTURES_CUBE_COUNT,
		TABLE_TEXTURES_3D_COUNT,
	};
	inline constexpr u32 TABLE_OFFSETS[TABLE_BINDING_COUNT] = {
		0,
		TABLE_SAMPLERS_COUNT,
		TABLE_SAMPLERS_COUNT + TABLE_TEXTURES_2D_COUNT,
		TABLE_SAMPLERS_COUNT + TABLE_TEXTURES_2D_COUNT + TABLE_TEXTURES_CUBE_COUNT,
	};
	inline constexpr u32 TABLE_TOTAL_SLOTS = TABLE_SAMPLERS_COUNT + TABLE_TEXTURES_2D_COUNT + TABLE_TEXTURES_CUBE_COUNT + TABLE_TEXTURES_3D_COUNT;
	inline constexpr u64 TABLE_BUFFER_BYTES = static_cast<u64>(TABLE_TOTAL_SLOTS) * sizeof(u64);

	inline constexpr u64 UPLOAD_RING_BLOCK_SIZE = 4ull * 1024 * 1024;

	inline bool IsDepthFormat(Format format) {
		return format == Format::D32Float;
	}

	inline bool IsPowerOfTwo(u64 value) {
		return value != 0 && (value & (value - 1)) == 0;
	}

	inline MTLPixelFormat ToMetalPixelFormat(Format format) {
		switch (format) {
		case Format::R8Unorm:
			return MTLPixelFormatR8Unorm;
		case Format::RGBA8Unorm:
			return MTLPixelFormatRGBA8Unorm;
		case Format::RGBA8SRGB:
			return MTLPixelFormatRGBA8Unorm_sRGB;
		case Format::BGRA8Unorm:
			return MTLPixelFormatBGRA8Unorm;
		case Format::BGRA8SRGB:
			return MTLPixelFormatBGRA8Unorm_sRGB;
		case Format::RGBA16Float:
			return MTLPixelFormatRGBA16Float;
		case Format::RG16Float:
			return MTLPixelFormatRG16Float;
		case Format::R32Uint:
			return MTLPixelFormatR32Uint;
		case Format::D32Float:
			return MTLPixelFormatDepth32Float;
		case Format::RGBA32Float:
			return MTLPixelFormatRGBA32Float;
		case Format::ASTC4x4Unorm:
			return MTLPixelFormatASTC_4x4_LDR;
		case Format::ASTC4x4SRGB:
			return MTLPixelFormatASTC_4x4_sRGB;
		case Format::E5B9G9R9UFloat:
			return MTLPixelFormatRGB9E5Float;
#if !TARGET_OS_IPHONE
		case Format::BC5Unorm:
			return MTLPixelFormatBC5_RGUnorm;
		case Format::BC7Unorm:
			return MTLPixelFormatBC7_RGBAUnorm;
		case Format::BC7SRGB:
			return MTLPixelFormatBC7_RGBAUnorm_sRGB;
		case Format::BC6HUFloat:
			return MTLPixelFormatBC6H_RGBUfloat;
#else
		case Format::BC5Unorm:
		case Format::BC7Unorm:
		case Format::BC7SRGB:
		case Format::BC6HUFloat:
			return MTLPixelFormatInvalid;
#endif
		case Format::Unknown:
		case Format::Count:
			break;
		}
		return MTLPixelFormatInvalid;
	}

	inline u32 FormatBytesPerRow(Format format, u32 width) {
		if (IsBlockCompressed(format)) {
			return ((width + 3u) / 4u) * 16u;
		}
		return static_cast<u32>(FormatLevelBytes(format, {static_cast<i32>(width), 1}));
	}

	inline u32 TableBindingOf(TextureDimension dimension) {
		switch (dimension) {
		case TextureDimension::Cube:
			return TABLE_TEXTURES_CUBE_BINDING;
		case TextureDimension::Texture3D:
			return TABLE_TEXTURES_3D_BINDING;
		default:
			return TABLE_TEXTURES_2D_BINDING;
		}
	}

	struct BufferResource {
		id<MTLBuffer> buffer = nil;
		void* mapped = nullptr;
		u64 deviceAddress = 0;
		u64 size = 0;
		BufferUsage usage = BufferUsage::None;
		MemoryAccess access = MemoryAccess::GPUOnly;
		ResourceState state = ResourceState::Undefined;
		bool resident = false;
		u64 residentSinceEpoch = 0;
		u32 contentVersion = 1;
	};

	struct TextureResource {
		id<MTLTexture> texture = nil;
		id<MTLTexture> view = nil;
		Vec2I size{};
		Format format = Format::Unknown;
		TextureUsage usage = TextureUsage::None;
		u32 mipLevels = 1;
		u32 samples = 1;
		u32 arrayLayers = 1;
		u32 depth = 1;
		TextureDimension dimension = TextureDimension::Texture2D;
		TextureSwizzle swizzle = TextureSwizzle::Identity;
		ResourceState state = ResourceState::Undefined;
		u32 tableIndex = TABLE_NONE;
		bool external = false;
		bool memoryless = false;
		u64 residentSinceEpoch = 0;
		u32 contentVersion = 1;
	};

	struct SamplerResource {
		id<MTLSamplerState> sampler = nil;
		SamplerDesc desc{};
		u32 tableIndex = TABLE_NONE;
	};

	struct PipelineResource {
		id<MTLRenderPipelineState> renderState = nil;
		id<MTLDepthStencilState> depthStencilState = nil;
		id<MTLComputePipelineState> computeState = nil;
		MTLPrimitiveType primitiveType = MTLPrimitiveTypeTriangle;
		MTLCullMode cullMode = MTLCullModeBack;
		MTLTriangleFillMode fillMode = MTLTriangleFillModeFill;
		f32 depthBiasConstant = 0.0f;
		f32 depthBiasSlope = 0.0f;
		bool dynamicDepthBias = false;
		MTLSize threadsPerThreadgroup = {1, 1, 1};
		bool isCompute = false;
		bool bindsTable = false;
		u32 pushConstantSize = 0;
		Format colorFormats[MAX_COLOR_ATTACHMENTS] = {};
		u32 colorFormatCount = 0;
		Format depthFormat = Format::Unknown;
		u32 samples = 1;
#if TARGET_OS_SIMULATOR
		id<MTLArgumentEncoder> vertexArgEncoders[TABLE_SET] = {};
		id<MTLArgumentEncoder> fragmentArgEncoders[TABLE_SET] = {};
		id<MTLArgumentEncoder> computeArgEncoders[TABLE_SET] = {};
#endif
		u32 setCount = 0;
		u32 declaredSets = 0;
		u64 setLayoutHash[TABLE_SET] = {};
		PipelineBindings bindings;
		u32 unwrittenReported[TABLE_SET] = {};
		bool skipWarned = false;
		str debugName;
	};

	struct PendingBufferUpload {
		id<MTLBuffer> staging = nil;
		u64 sourceOffset = 0;
		id<MTLBuffer> target = nil;
		u64 targetOffset = 0;
		u64 size = 0;
		bool ownedStaging = true;
	};

	struct PendingTextureUpload {
		id<MTLBuffer> staging = nil;
		u64 sourceOffset = 0;
		TextureHandle target{};
		RectI region{};
		u32 mipLevel = 0;
		u32 layer = 0;
		bool ownedStaging = true;
	};

	struct TableRelease {
		u32 binding = 0;
		u32 index = 0;
	};

	struct DeletionQueue {
		std::vector<id<MTLBuffer>> buffers;
		std::vector<id<MTLTexture>> textures;
		std::vector<id<MTLSamplerState>> samplers;
		std::vector<id<MTLRenderPipelineState>> renderPipelines;
		std::vector<id<MTLComputePipelineState>> computePipelines;
		std::vector<id<MTLDepthStencilState>> depthStates;
		Vector<TableRelease> tableReleases{GetMemoryResource(MemTag::Graphics)};
	};

	// non-owning pointers: targets stay alive through the frame via pools, uploadRing, or DeletionQueue
	struct ResolvedWrite {
		u32 binding = 0;
		DescriptorType type = DescriptorType::UniformBuffer;
		u64 slotValue = 0;
		u64 bufferOffset = 0;
		__unsafe_unretained id<MTLResource> resource = nil;
		__unsafe_unretained id<MTLSamplerState> sampler = nil;
		MTLResourceUsage usage = MTLResourceUsageRead;
		u64 residentSinceEpoch = 0;
		u64 residentRemovalEpoch = 0;
	};

	struct TransientSetEntry {
#if TARGET_OS_SIMULATOR
		u32 pipelineIndex = 0;
#endif
		u32 setIndex = 0;
		u64 hash = 0;
		u32 writeCount = 0;
		ResolvedWrite writes[TransientSetWriter::MAX_WRITES]{};
		__unsafe_unretained id<MTLBuffer> argBuffer = nil;
		u64 argOffset = 0;
#if TARGET_OS_SIMULATOR
		__unsafe_unretained id<MTLBuffer> fragArgBuffer = nil;
		u64 fragArgOffset = 0;
#endif
	};
	static_assert(std::is_trivially_destructible_v<TransientSetEntry>, "TransientSetEntry must avoid per-frame ARC churn");

	struct UploadRingBlock {
		BufferHandle handle{};
		id<MTLBuffer> buffer = nil;
		u8* mapped = nullptr;
		u64 capacity = 0;
		u64 used = 0;
	};

	struct BoundSet {
		u64 layoutHash = 0;
		u32 pushConstantSize = 0;
		bool bound = false;
	};

	struct DeviceImpl;

	struct CommandListImpl {
		DeviceImpl* device = nullptr;
		id<MTLCommandBuffer> commandBuffer = nil;
		id<MTLRenderCommandEncoder> renderEncoder = nil;
		id<MTLComputeCommandEncoder> computeEncoder = nil;
		id<MTLBlitCommandEncoder> blitEncoder = nil;

		bool inRenderPass = false;
		RectI passArea{};
		Format passColorFormats[MAX_COLOR_ATTACHMENTS] = {};
		u32 passColorCount = 0;
		Format passDepthFormat = Format::Unknown;
		u32 passSamples = 1;

		u32 boundPipelineIndex = 0;
		bool pipelineRefused = false;
		FrontFace frontFace = FrontFace::Clockwise;
		bool frontFaceSet = false;

		id<MTLBuffer> indexBuffer = nil;
		MTLIndexType indexType = MTLIndexTypeUInt32;
		u32 indexStride = 4;

		// compute bindings cached so encoder switches preserve state
		TransientSet computeSets[TABLE_SET]{};
		BoundSet boundSets[2][TABLE_SET]{};
		bool setsChecked = false;
		u8 computePushData[256]{};
		u32 computePushSize = 0;
		bool computePipelineApplied = false;

		struct EncoderResidentEntry {
			const void* resource = nullptr;
			MTLResourceUsage usage = MTLResourceUsageRead;
		};
		u64 encoderResidentEpoch = 0;
		Vector<EncoderResidentEntry> encoderUsedResources{GetMemoryResource(MemTag::Graphics)};
	};

	struct FrameContext {
		CommandList commandList;
		CommandListImpl commandListImpl;
		id<MTLCommandBuffer> lastSubmitted = nil;
		u64 submissionId = 0;
		std::vector<UploadRingBlock> uploadRing;
		u32 uploadRingActiveBlock = 0;
		DeletionQueue deletionQueue;
		Vector<TransientSetEntry> transientSets{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> transientSetBuckets{GetMemoryResource(MemTag::Graphics)};
	};

	struct DescriptorTable {
		id<MTLBuffer> buffer = nil;
		u64* slots = nullptr;
		u32 nextSlot[TABLE_BINDING_COUNT] = {};
		Vector<u32> freeSlots[TABLE_BINDING_COUNT] = {
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
		};
	};

	struct PresentSyncState {
		std::mutex mutex;
		std::condition_variable cv;
		u64 submitted = 0;
		u64 completed = 0;
	};

	class DisplayVsyncClock;

	struct SwapChainImpl {
		DeviceImpl* device = nullptr;
		NativeWindowHandle window{};
		CAMetalLayer* layer = nil;
		Format format = Format::BGRA8Unorm;
		Vec2I nativeSize{};
		Vec2I size{};
		bool vsync = true;
		SurfaceRotation rotation = SurfaceRotation::None;
		SurfaceRotation simulatedRotation = SurfaceRotation::None;
		bool needsRecreate = false;

		id<CAMetalDrawable> currentDrawable = nil;
		TextureHandle currentImage{};
		bool acquired = false;

		std::shared_ptr<PresentSyncState> presentSync = std::make_shared<PresentSyncState>();
		PresentQueue presentQueue{};
	};

	struct DeviceImpl {
		id<MTLDevice> device = nil;
		id<MTLCommandQueue> queue = nil;
		id<MTLBinaryArchive> binaryArchive = nil;
		mutable bool binaryArchiveDirty = false;
		bool binaryArchiveHasEntries = false;
		mutable Vector<u8> cachedPipelineBlob{GetMemoryResource(MemTag::Graphics)};
		id<MTLSharedEvent> timelineEvent = nil;
		u64 timelineCounter = 0;

		Vector<AdapterInfo> adapters{GetMemoryResource(MemTag::Graphics)};
		u32 selectedAdapter = 0;
		i32 forceAdapterIndex = -1;
		bool headless = false;
		bool enableValidation = false;
		bool supportsBC = false;
		bool supportsASTC = false;
		bool supportsCubeArray = true;
		bool supportsWireframe = true;
#if TARGET_OS_SIMULATOR
		bool supportsTier2ArgumentBuffers = false;
#endif
		bool supportsDisplaySync = true;
		bool supportsMemoryless = false;

		std::thread::id ownerThread;

		ResourcePool<BufferResource> buffers;
		ResourcePool<TextureResource> textures;
		ResourcePool<SamplerResource> samplers;
		ResourcePool<PipelineResource> pipelines;

		DescriptorTable table;
		// live resources kept resident for indirect access (device addresses + bindless table)
		std::vector<id<MTLResource>> residentBuffers;
		std::vector<id<MTLResource>> residentTableTextures;
		bool residentListDirty = true;
		u64 residentEpoch = 0;
		u64 residentRemovalEpoch = 0;

		FrameContext frames[FRAMES_IN_FLIGHT];
		u32 frameIndex = 0;
		bool inFrame = false;

		std::vector<PendingBufferUpload> pendingUploads;
		std::vector<PendingTextureUpload> pendingTextureUploads;

		Vector<SwapChain*> swapChains{GetMemoryResource(MemTag::Graphics)};
		PresentQueue presentQueue{};
		std::shared_ptr<std::atomic<f64>> gpuFrameSeconds;
		DisplayVsyncClock* displayClock = nullptr;
		u64 lastSyncedTick = 0;
		u64 frameAcquireTicks = 0;
		bool frameAcquireCrossedTick = false;
		u32 acquireStallStreak = 0;
		u32 acquireDrainCooldown = 0;
		bool usePresentedFallback = false;

		// device loss / recovery state
		bool lost = false;
		bool lossSimulated = false;
		u32 simulatedRebuildFailures = 0;
		u32 failedRebuilds = 0;
		bool deadPipelineWarned = false;
		str rebuildFailure;
		LossHistory losses;
		std::chrono::steady_clock::time_point created = std::chrono::steady_clock::now();
		std::chrono::steady_clock::time_point lostAt{};
		std::chrono::steady_clock::time_point nextRebuild{};

		bool CreateCore();
		void DestroyCore();
		void ReleaseAllObjects();

		bool CreateBufferObject(BufferResource& resource, const char* debugName);
		bool CreateTextureObjects(TextureResource& resource, const char* debugName);
		bool CreateSamplerObject(SamplerResource& resource);

		bool CreateTable();
		void DestroyTable();
		u32 AllocateTableSlot(u32 binding);
		void WriteTableSlot(u32 binding, u32 slot, u64 resourceId);
		void ClearTableSlot(u32 binding, u32 slot);

		void RefreshResidentLists();
		void MakeGlobalResourcesResident(id<MTLRenderCommandEncoder> encoder);
		void MakeGlobalResourcesResident(id<MTLComputeCommandEncoder> encoder);

		UploadRingBlock& EnsureUploadSpace(u64 size, u64 alignment);
		void DestroyUploadRings();

		DeletionQueue& DeletionQueueForDestroy();
		void FlushDeletionQueue(DeletionQueue& queue);

		bool HasPendingUploads() const { return !pendingUploads.empty() || !pendingTextureUploads.empty(); }
		void RecordPendingUploads(id<MTLCommandBuffer> cmdBuf, DeletionQueue& staging);
		void FlushPendingUploads();
		void DiscardPendingUploads();

		struct UnwrittenTexture {
			u32 key = 0;
			id<MTLTexture> texture = nil;
		};
		id<MTLBuffer> unwrittenBuffer = nil;
		id<MTLSamplerState> unwrittenSampler = nil;
		std::vector<UnwrittenTexture> unwrittenTextures;

		id<MTLTexture> GetUnwrittenTexture(const PipelineBinding& binding);
		bool ResolveUnwritten(const PipelineBinding& binding, ResolvedWrite& out);

		struct DepthClearEntry {
			Format format = Format::Unknown;
			u32 samples = 1;
			id<MTLRenderPipelineState> pipeline = nil;
		};
		std::vector<DepthClearEntry> depthClearPipelines;
		id<MTLDepthStencilState> depthClearState = nil;

		id<MTLRenderPipelineState> DepthClearPipeline(Format depthFormat, u32 samples);
		void WaitForSubmission(u64 targetValue);
		void StopDisplayClock();
		void MarkLost(const char* call);

		static FrameSync SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds, u64 frameStartTicks);
	};

#define SLT_MTL_ASSERT_MAIN_THREAD(impl) \
	SLT_CORE_ASSERT_MSG(std::this_thread::get_id() == (impl)->ownerThread, "RHI::Device called from a non-owner thread")

	void SetLabel(id object, const char* debugName);
	bool ConfigureMetalLayer(SwapChainImpl& chain);
	void ReleaseSwapChainDrawable(SwapChainImpl& chain);
	void EndActiveNonRenderEncoder(CommandListImpl& impl);

} // namespace Shalltear::RHI
