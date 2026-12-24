#pragma once

#include "Graphics/DeviceLossPolicy.h"
#include "Graphics/PipelineBindings.h"
#include "Graphics/PresentPolicy.h"
#include "Graphics/RHIResourcePool.h"

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Log.h"

#include <webgpu/webgpu.h>

#include <chrono>
#include <string_view>
#include <thread>

namespace Shalltear::RHI {

	inline constexpr u64 HEAP_ALIGNMENT = 256;
	inline constexpr u64 HEAP_FIRST_OFFSET = 256;
	inline constexpr u64 HEAP_INITIAL_CAPACITY = 64ull << 20;
	inline constexpr u64 HEAP_MIN_RESERVE = 8ull << 20;
	inline constexpr u64 RING_BLOCK_SIZE = 4ull << 20;
	inline constexpr u64 SLOT_SIZE = 256;
	inline constexpr u64 SLOT_PAGE_SIZE = 512ull << 10;
	inline constexpr u64 STAGING_PAGE_SIZE = 1ull << 20;
	inline constexpr size_t QUEUED_FRAMES_LIMIT = 16;
	inline constexpr f64 QUEUED_REFRESHES_LIMIT = 2.0;
	// above delay of a work-done future reaching game thread
	inline constexpr f64 QUEUED_SECONDS_FLOOR = 0.008;
	inline constexpr u64 INDIRECT_ARGUMENT_STRIDE = 16;
	inline constexpr u32 MAX_DYNAMIC_OFFSETS = 12;
	inline constexpr u32 BASES_WORDS = static_cast<u32>(SLOT_SIZE / 4);
	// must match SHALLTEAR_BASE_BINDINGS in ShalltearAddress.hlsli
	inline constexpr u32 BASES_PER_SET = 32;
	inline constexpr u32 BASES_SETS = BASES_WORDS / BASES_PER_SET;
	inline constexpr u32 SET3_PUSH_BINDING = 0;
	inline constexpr u32 SET3_HEAP_BINDING = 1;
	inline constexpr u32 SET3_BASES_BINDING = 2;
	// must match TextureTable.hlsli's WGSL bindings
	inline constexpr u32 SET3_TABLE_REPEAT_BINDING = 3;
	inline constexpr u32 SET3_TABLE_CLAMP_BINDING = 4;
	inline constexpr u32 SET3_TABLE_COLOR_BINDING = 5;
	inline constexpr u32 SET3_TABLE_DATA_BINDING = 6;
	inline constexpr u32 SET3_TABLE_CUBE_BINDING = 7;
	// entry bits must match TextureTable.hlsli's WGSL column
	inline constexpr u32 TABLE_LAYER_MASK = 0x7FFFFu;
	inline constexpr u32 TABLE_DATA_BIT = 0x80000u;
	inline constexpr u32 TABLE_COLOR = 0;
	inline constexpr u32 TABLE_DATA = 1;
	inline constexpr u32 TABLE_CUBE = 2;
	inline constexpr u32 TABLE_ARRAYS = 3;
	inline constexpr u32 TABLE_LAYER_SIZE = 1024;
	inline constexpr u32 TABLE_LAYER_MIPS = 11;
	inline constexpr u32 CUBE_FACES = 6;
	inline constexpr u32 NO_LAYOUT = ~0u;
	inline constexpr u32 NO_SLOT = ~0u;

	struct HeapRange {
		u64 offset = 0;
		u64 size = 0;
	};

	struct BufferResource {
		u64 size = 0;
		BufferUsage usage = BufferUsage::None;
		MemoryAccess access = MemoryAccess::GPUOnly;
		ResourceState state = ResourceState::Undefined;
		bool inHeap = false;
		bool ring = false;
		HeapRange range;
		WGPUBuffer buffer = nullptr;
		u64 gpuSize = 0;
		u8* cpu = nullptr;
		u64 cpuSize = 0;
		u64 dirtyBegin = 0;
		u64 dirtyEnd = 0;
		bool dirtyListed = false;
		u32 contentVersion = 1;
	};

	struct TextureResource {
		WGPUTexture texture = nullptr;
		WGPUTextureView view = nullptr;
		// 1 2D view per slice/mip, at mip * arrayLayers + layer
		Vector<WGPUTextureView> levelViews{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
		Format format = Format::Unknown;
		TextureUsage usage = TextureUsage::None;
		u32 mipLevels = 1;
		u32 samples = 1;
		u32 arrayLayers = 1;
		u32 depth = 1;
		TextureDimension dimension = TextureDimension::Texture2D;
		TextureSwizzle swizzle = TextureSwizzle::Identity;
		u32 tableIndex = TABLE_NONE;
		u32 tableArray = 0;
		u32 tableLayer = 0;
		u32 contentVersion = 0;
		u32 tableVersion = 0;
		bool tableFilled = false;
		ResourceState state = ResourceState::Undefined;
	};

	struct SamplerResource {
		WGPUSampler sampler = nullptr;
		u32 tableIndex = TABLE_NONE;
		SamplerDesc desc;
	};

	enum class BindingKind : u8 {
		UniformBuffer = 0,
		StorageBuffer,
		ReadOnlyStorageBuffer,
		Texture,
		Sampler,
	};

	struct ShaderBinding {
		u32 group = 0;
		u32 binding = 0;
		BindingKind kind = BindingKind::UniformBuffer;
		WGPUShaderStage visibility = WGPUShaderStage_None;
		WGPUTextureViewDimension viewDimension = WGPUTextureViewDimension_Undefined;
		WGPUTextureSampleType sampleType = WGPUTextureSampleType_Undefined;
		bool multisampled = false;
		WGPUSamplerBindingType samplerType = WGPUSamplerBindingType_Undefined;
		bool dynamicOffset = false;
	};

	struct ShaderInterface {
		Vector<ShaderBinding> bindings{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> overrides{GetMemoryResource(MemTag::Graphics)};
	};

	bool ScanWGSL(std::string_view text, WGPUShaderStage stage, ShaderInterface& out, str& outError);
	bool MergeInterface(const ShaderInterface& stage, ShaderInterface& merged, str& outError);

	struct GroupLayout {
		WGPUBindGroupLayout layout = nullptr;
		Vector<ShaderBinding> entries{GetMemoryResource(MemTag::Graphics)};
		u32 dynamicCount = 0;
		u64 hash = 0;
	};

	struct PipelineVariant {
		FrontFace face = FrontFace::Clockwise;
		f32 biasConstant = 0.0f;
		f32 biasSlope = 0.0f;
		WGPURenderPipeline pipeline = nullptr;
	};

	struct PipelineResource {
		bool compute = false;
		WGPUComputePipeline computePipeline = nullptr;
		WGPUPipelineLayout layout = nullptr;
		WGPUShaderModule vertexModule = nullptr;
		WGPUShaderModule pixelModule = nullptr;
		WGPUShaderModule computeModule = nullptr;
		u32 groupLayouts[MAX_DESCRIPTOR_SETS] = {NO_LAYOUT, NO_LAYOUT, NO_LAYOUT, NO_LAYOUT};
		u32 groupCount = 0;
		bool pushBlock = false;
		bool basesBlock = false;
		Vector<PipelineVariant> variants{GetMemoryResource(MemTag::Graphics)};
		Vector<str> constantKeys{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> constantValues{GetMemoryResource(MemTag::Graphics)};
		PipelineBindings bindings;
		// bit per slot
		u32 unwrittenReported[MAX_DESCRIPTOR_SETS] = {};
		u32 setCount = 0;
		u32 pushConstantSize = 0;
		BlendMode blend = BlendMode::Opaque;
		DepthMode depth = DepthMode::TestWrite;
		DepthCompare depthCompare = DepthCompare::NearerOrEqual;
		CullMode cull = CullMode::Back;
		PrimitiveTopology topology = PrimitiveTopology::TriangleList;
		Format colorFormats[MAX_COLOR_ATTACHMENTS] = {};
		u32 colorFormatCount = 0;
		Format depthFormat = Format::Unknown;
		u32 samples = 1;
		bool dynamicDepthBias = false;
		f32 depthBiasConstant = 0.0f;
		f32 depthBiasSlope = 0.0f;
		bool skipWarned = false;
		str debugName;

		bool IsLive() const { return compute ? computePipeline != nullptr : !variants.empty(); }
	};

	struct HeapBase {
		u32 word;
		u32 offset;
	};

	struct TransientRecord {
		u32 setIndex = 0;
		u32 layoutIndex = NO_LAYOUT;
		// reference released with frame records
		WGPUBindGroup group = nullptr;
		u32 dynamicOffsets[MAX_DYNAMIC_OFFSETS] = {};
		u32 dynamicCount = 0;
		// idx into FrameContext::bases/entries
		u32 firstBase = 0;
		u32 baseCount = 0;
		u32 firstEntry = 0;
		u32 entryCount = 0;
		// bit per heap entry, rebound after heap growth
		u32 heapEntries = 0;
		u32 heapGeneration = 0;
	};

	struct GroupKeyEntry {
		u32 binding;
		u64 object;
		u64 offset;
		u64 size;
	};

	struct CachedGroup {
		u32 layoutIndex = NO_LAYOUT;
		Vector<GroupKeyEntry> entries{GetMemoryResource(MemTag::Graphics)};
		WGPUBindGroup group = nullptr;
		u64 lastUsedFrame = 0;
	};

	struct SlotPage {
		WGPUBuffer buffer = nullptr;
		u8* cpu = nullptr;
		u64 used = 0;
		u64 flushed = 0;
	};

	struct SlotRef {
		u32 page = NO_SLOT;
		u32 offset = 0;
	};

	struct StagingPage {
		WGPUBuffer buffer = nullptr;
		u64 capacity = 0;
		u64 used = 0;
		WGPUFuture map{};
	};

	struct ReadbackCopy {
		u32 page = 0;
		u64 stagingOffset = 0;
		BufferHandle target;
		u64 targetOffset = 0;
		u64 bytes = 0;
		u32 rowBytes = 0;
		u32 paddedRowBytes = 0;
		u32 rows = 0;
	};

	struct QueuedFrame {
		WGPUFuture workDone{};
		f64 submitted = 0.0;
	};

	struct RingBlock {
		BufferHandle handle;
		u64 capacity = 0;
		u64 used = 0;
	};

	struct TableLayer {
		u32 array = 0;
		u32 layer = 0;
	};

	struct DeletionQueue {
		Vector<WGPUBuffer> buffers{GetMemoryResource(MemTag::Graphics)};
		Vector<HeapRange> ranges{GetMemoryResource(MemTag::Graphics)};
		Vector<u8*> memory{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUTexture> textures{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUTextureView> views{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUSampler> samplers{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPURenderPipeline> renderPipelines{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUComputePipeline> computePipelines{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUPipelineLayout> layouts{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUShaderModule> modules{GetMemoryResource(MemTag::Graphics)};
		Vector<TableLayer> tableLayers{GetMemoryResource(MemTag::Graphics)};

		bool IsEmpty() const {
			return buffers.empty() && ranges.empty() && memory.empty() && textures.empty() && views.empty() && samplers.empty() &&
				   renderPipelines.empty() && computePipelines.empty() && layouts.empty() && modules.empty() && tableLayers.empty();
		}
	};

	struct CommandListImpl {
		DeviceImpl* device = nullptr;
		WGPUCommandEncoder encoder = nullptr;
		WGPURenderPassEncoder renderPass = nullptr;
		WGPUComputePassEncoder computePass = nullptr;
		u32 boundPipelineIndex = 0;
		bool pipelineRefused = false;
		bool inRenderPass = false;
		FrontFace frontFace = FrontFace::Clockwise;
		f32 biasConstant = 0.0f;
		f32 biasSlope = 0.0f;
		u32 sets[MAX_DESCRIPTOR_SETS] = {};
		SlotRef push;
		SlotRef bases;
		bool basesValid = false;
		u32 basesWords[BASES_WORDS] = {};
		BufferHandle indexBuffer;
		bool sixteenBit = false;
		// set on open pass encoder
		WGPURenderPipeline appliedRender = nullptr;
		WGPUComputePipeline appliedCompute = nullptr;
		WGPUBindGroup appliedGroups[MAX_DESCRIPTOR_SETS] = {};
		u32 appliedOffsets[MAX_DESCRIPTOR_SETS][MAX_DYNAMIC_OFFSETS] = {};
		u32 appliedOffsetCounts[MAX_DESCRIPTOR_SETS] = {};
		bool indexApplied = false;
		RectI passArea{};
		Format passColorFormats[MAX_COLOR_ATTACHMENTS] = {};
		u32 passColorCount = 0;
		Format passDepthFormat = Format::Unknown;
		u32 passSamples = 1;
	};

	struct FrameContext {
		static constexpr u32 RECORD_SLOTS = 256;
		static constexpr u32 RECORD_PROBES = 8;

		CommandList commandList;
		CommandListImpl commandListImpl;
		DeletionQueue deletionQueue;
		Vector<RingBlock> ring{GetMemoryResource(MemTag::Graphics)};
		u32 ringActive = 0;
		Vector<TransientRecord> records{GetMemoryResource(MemTag::Graphics)};
		Vector<HeapBase> bases{GetMemoryResource(MemTag::Graphics)};
		Vector<WGPUBindGroupEntry> entries{GetMemoryResource(MemTag::Graphics)};
		Vector<StagingPage> staging{GetMemoryResource(MemTag::Graphics)};
		Vector<ReadbackCopy> readbacks{GetMemoryResource(MemTag::Graphics)};
		Vector<u64> recordKeys{GetMemoryResource(MemTag::Graphics)};
		u32 recordSlots[RECORD_SLOTS] = {};
	};

	struct SwapChainImpl {
		DeviceImpl* device = nullptr;
		NativeWindowHandle window;
		Format format = Format::Unknown;
		Vec2I size{};
		WGPUSurface surface = nullptr;
		WGPUTextureFormat surfaceFormat = WGPUTextureFormat_Undefined;
		bool configured = false;
		TextureHandle image;
		bool acquired = false;
		bool copyRecorded = false;
	};

	struct TableArray {
		WGPUTexture texture = nullptr;
		WGPUTextureView view = nullptr;
		// cubes (not layers) for cube array
		u32 capacity = 0;
		u32 used = 0;
		Vector<u32> freeLayers{GetMemoryResource(MemTag::Graphics)};
		bool fullWarned = false;
	};

	struct UnwrittenTexture {
		WGPUTexture texture = nullptr;
		WGPUTextureView view = nullptr;
	};

	enum class BlitKind : u8 {
		Mip = 0,
		Table,
		TableGreenFromAlpha,
		DepthClear,
	};

	struct DeviceImpl {
		WGPUInstance instance = nullptr;
		WGPUAdapter adapter = nullptr;
		WGPUDevice device = nullptr;
		WGPUQueue queue = nullptr;

		Vector<AdapterInfo> adapters{GetMemoryResource(MemTag::Graphics)};
		DeviceDesc desc;
		WGPULimits limits = WGPU_LIMITS_INIT;
		WGPUAdapterType adapterType = WGPUAdapterType_Unknown;
		WGPUBackendType backendType = WGPUBackendType_Undefined;
		u32 vendorId = 0;
		u32 deviceId = 0;
		bool compressionBC = false;
		bool compressionASTC = false;
		bool timestamps = false;
		bool componentSwizzle = false;
		bool swizzleWarned = false;

		bool lost = false;
		bool lossSimulated = false;
		bool deadPipelineWarned = false;
		bool heapFullWarned = false;
		str lostMessage;
		str failure;
		u32 failedRebuilds = 0;
		u32 simulatedFailures = 0;
		LossHistory losses;
		std::chrono::steady_clock::time_point created = std::chrono::steady_clock::now();
		std::chrono::steady_clock::time_point lostAt{};
		std::chrono::steady_clock::time_point nextRebuild{};

		ResourcePool<BufferResource> buffers;
		ResourcePool<TextureResource> textures;
		ResourcePool<SamplerResource> samplers;
		ResourcePool<PipelineResource> pipelines;

		WGPUBuffer heap = nullptr;
		u64 heapCapacity = 0;
		u32 heapGeneration = 0;
		u64 heapLimit = 0;
		Vector<HeapRange> heapFree{GetMemoryResource(MemTag::Graphics)};
		u64 heapPeak = 0;
		u64 frameHeapGrowth = 0;
		Vector<u32> dirtyBuffers{GetMemoryResource(MemTag::Graphics)};

		Vector<SlotPage> slotPages{GetMemoryResource(MemTag::Graphics)};
		u32 slotPage = 0;
		SlotRef zeroPush;
		WGPUBuffer indirectArguments = nullptr;
		u64 indirectCapacity = 0;
		u64 indirectUsed = 0;
		WGPUBuffer copyScratch = nullptr;
		u64 copyScratchCapacity = 0;

		Vector<GroupLayout> groupLayouts{GetMemoryResource(MemTag::Graphics)};
		HashMap<u64, u32> groupLayoutByHash{GetMemoryResource(MemTag::Graphics)};
		WGPUBindGroupLayout emptyLayout = nullptr;
		WGPUBindGroup emptyGroup = nullptr;
		HashMap<u64, CachedGroup> groupCache{GetMemoryResource(MemTag::Graphics)};
		HashMap<u64, WGPUBindGroup> set3Groups{GetMemoryResource(MemTag::Graphics)};

		TableArray tableArrays[TABLE_ARRAYS];
		WGPUSampler tableRepeat = nullptr;
		WGPUSampler tableClamp = nullptr;

		HashMap<u32, UnwrittenTexture> unwrittenTextures{GetMemoryResource(MemTag::Graphics)};
		WGPUSampler unwrittenSamplers[3] = {};
		WGPUBuffer unwrittenBuffer = nullptr;

		WGPUBindGroupLayout blitLayout = nullptr;
		WGPUPipelineLayout blitPipelineLayout = nullptr;
		WGPUShaderModule blitModule = nullptr;
		WGPUSampler blitSampler = nullptr;
		HashMap<u32, WGPURenderPipeline> blitPipelines{GetMemoryResource(MemTag::Graphics)};

		FrameContext frames[FRAMES_IN_FLIGHT];
		Vector<QueuedFrame> queuedFrames{GetMemoryResource(MemTag::Graphics)};
		f64 refreshSeconds = 1.0 / 60.0;
		u32 frameIndex = 0;
		u64 frameNumber = 0;
		bool inFrame = false;
		DeletionQueue immediateDeletions;

		Vector<SwapChain*> swapChains{GetMemoryResource(MemTag::Graphics)};

		std::thread::id mainThread;

		bool Wait(WGPUFuture future);
		bool IsDone(WGPUFuture future);
		void RetireQueuedFrames(bool all);
		bool CreateCore(bool rebuild);
		void DestroyCore();
		bool CreateObjects();
		void ReleaseObjects();
		bool RestoreObjects();
		void MarkLost(const char* reason);

		bool SupportsTextureFormat(Format format, TextureUsage usage) const;
		bool CreateBufferObject(BufferResource& resource, const char* debugName);
		bool CreateTextureObjects(TextureResource& resource, const char* debugName);
		bool CreateSamplerObject(SamplerResource& resource);
		void ReleaseTextureViews(TextureResource& resource, DeletionQueue& queue);
		WGPUTextureView LevelView(TextureResource& resource, u32 mip, u32 layer);
		void FlushDeletionQueue(DeletionQueue& queue);
		DeletionQueue& DeletionQueueForDestroy();

		bool CreateHeap(u64 capacity);
		bool AllocateHeapRange(u64 size, HeapRange& out);
		void FreeHeapRange(HeapRange range);
		bool GrowHeap(u64 needed);
		void EnsureHeapReserve();
		WGPUBuffer GPUBufferOf(const BufferResource& resource, u64& outBase) const;
		void MarkDirty(u32 bufferIndex, BufferResource& resource, u64 begin, u64 end);
		void FlushCPUWrites();
		SlotRef AllocateSlot(u8*& outCPU);
		WGPUBuffer SlotBuffer(SlotRef slot) const;
		void ResetSlots();
		bool EnsureIndirectSpace(u64& outOffset);
		bool EnsureCopyScratch(u64 size);
		StagingPage* AllocateStaging(FrameContext& frame, u64 size, u32& outPage, u64& outOffset);
		void RequestReadbackMaps(FrameContext& frame);
		void CollectReadbacks(FrameContext& frame);
		RingBlock& EnsureRingSpace(u64 size, u64 alignment);

		u32 FindOrCreateGroupLayout(Vector<ShaderBinding>& entries);
		bool BuildPipelineLayout(const ShaderInterface& shader, bool compute, PipelineResource& out, const char* name);
		WGPUBindGroup Set3Group(const PipelineResource& pipeline, SlotRef push, SlotRef bases);
		WGPUBindGroup FindOrCreateGroup(u32 layoutIndex, std::span<const WGPUBindGroupEntry> entries, std::string_view name);
		bool RefreshRecord(FrameContext& frame, TransientRecord& record, std::string_view name);
		void ReleaseRecords(FrameContext& frame);
		void DropCachedGroupsReferencing(u64 object);
		void TrimGroupCache();
		void ClearGroupCaches();
		void ReleaseSet3Groups();
		bool UnwrittenEntry(const ShaderBinding& binding, WGPUBindGroupEntry& entry);
		void ReleaseUnwrittenObjects();
		bool CreateTableObjects();
		void ReleaseTableObjects();
		bool IsTableBinding(const ShaderBinding& binding) const;
		bool TableEntry(u32 binding, WGPUBindGroupEntry& entry) const;
		bool CreateTableArray(u32 array, u32 capacity, WGPUTexture& outTexture, WGPUTextureView& outView);
		bool GrowTableArray(u32 array);
		bool AcquireTableLayer(u32 array, u32& outLayer);
		u32 TableIndexOf(TextureResource& resource);
		void FillTableLayer(TextureResource& resource);

		bool CreateSurface(SwapChainImpl& chain);
		void ConfigureSurface(SwapChainImpl& chain);
		TextureHandle CreateChainImage(const SwapChainImpl& chain);
		void DestroyChainImage(SwapChainImpl& chain);
		void UnconfigureSurfaces();
		void ConfigureSurfaces();
		bool CopyToCanvas(SwapChainImpl& chain, WGPUCommandEncoder encoder);
		void RecordCanvasCopies(WGPUCommandEncoder encoder);
		static FrameSync SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds);

		WGPURenderPipeline RenderVariant(PipelineResource& pipeline, FrontFace face, f32 biasConstant, f32 biasSlope);
		bool EnsureBlitObjects();
		WGPURenderPipeline BlitPipeline(WGPUTextureFormat format, BlitKind kind);
		WGPURenderPipeline DepthClearPipeline(u32 samples);
		void EncodeBlit(WGPUCommandEncoder encoder, WGPURenderPipeline pipeline, WGPUTextureView source, WGPUTextureView target);
		void EncodeMips(WGPUCommandEncoder encoder, TextureResource& resource);

		WGPUCommandEncoder BeginImmediate();
		void SubmitImmediate(WGPUCommandEncoder encoder, bool wait);
		void EndComputePass(CommandListImpl& list);
		void SplitFrameEncoder();

		void PushErrorScope(bool always = false);
		bool PopErrorScope(const char* what, std::string_view name, bool always = false);
		WGPUErrorType PopScope(str& outMessage);
	};

#define SLT_RHI_ASSERT_MAIN_THREAD(impl) \
	SLT_CORE_ASSERT_MSG(std::this_thread::get_id() == (impl)->mainThread, "RHI calls are main-thread-only in v1")

	WGPUStringView ToStringView(std::string_view text);
	std::string_view FromStringView(WGPUStringView view);
	WGPUTextureFormat ToWebGPUFormat(Format format);
	bool IsDepthFormat(Format format);
	bool IsColorRenderable(Format format);
	u32 FormatBlockBytes(Format format);
	u32 FormatBlockSize(Format format);
	const char* FeatureName(WGPUFeatureName feature);

	inline u64 AlignUp(u64 value, u64 alignment) {
		return (value + alignment - 1) & ~(alignment - 1);
	}

	namespace WebGPUInternal {
		DeviceImpl* ImplOf(const Device& device);
		// test hook: extra feature for next Device::Create to require
		void RequireFeatureForTest(WGPUFeatureName feature);
		u64 GetHeapCapacity(const Device& device);
		u32 GetTableCapacity(const Device& device, u32 array);
		u32 GetPipelineVariantCount(const Device& device, PipelineHandle pipeline);
		bool GrowHeapForTest(Device& device, u64 capacity);
		size_t GetQueuedFrameCount(const Device& device);
	} // namespace WebGPUInternal

} // namespace Shalltear::RHI
