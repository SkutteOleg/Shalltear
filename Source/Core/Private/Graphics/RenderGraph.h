#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Types.h"

namespace Shalltear {
	namespace RHI {
		class CommandList;
		class Device;
	} //namespace RHI
} // namespace Shalltear

namespace Shalltear::GraphicsInternal {

	using GraphResourceId = u16;
	inline constexpr GraphResourceId INVALID_GRAPH_RESOURCE = 0xFFFF;

	enum class GraphResourceKind : u8 {
		Imported,
		Transient,
		Virtual,
		Buffer
	};

	struct GraphResource {
		GraphResourceKind kind = GraphResourceKind::Imported;
		bool sink = false;
		RHI::TextureHandle texture;
		RHI::BufferHandle buffer;
		RHI::ResourceState finalState = RHI::ResourceState::Undefined;
		u16 refCount = 0;
		RHI::TextureDesc desc;
		i32 firstPass = -1;
		i32 lastPass = -1;
		RHI::ResourceState lastState = RHI::ResourceState::Undefined;
		bool lastWrite = false;
		bool accessed = false;
		bool defined = false;
	};

	inline constexpr u32 MAX_PASS_ACCESSES = 9;

	struct GraphAccess {
		GraphResourceId resource = INVALID_GRAPH_RESOURCE;
		RHI::ResourceState state = RHI::ResourceState::Undefined;
		bool write = false;
		bool unorderedBarrier = false;
		// whole resource written, prior content unused
		bool whole = false;
		bool loads = false;
		bool stores = false;
	};

	struct PassWork {
		u64 key = 0;
		u32 index = 0;
		u32 subIndex = 0;
		u32 element = 0;
		bool flag = false;
		u8 step = 0;
		bool produced = false;
		u8 items = 0;
	};

	struct GraphPass;

	struct GraphExecution {
		RHI::CommandList* cmd = nullptr;
		RHI::Device* device = nullptr;
		u32 drawCalls = 0;
		u32 triangles = 0;
		// set by recorder attaching pass's folded resolve (else resolved after pass)
		bool resolveAttached = false;
		RHI::TextureHandle resolveSource;
		RHI::TextureHandle resolveTarget;
	};

	using PassRecordFn = void (*)(GraphExecution& exec, const GraphPass& pass);

	struct GraphPass {
		const char* name = nullptr;
		PassRecordFn record = nullptr;
		PassWork work{};
		u16 firstAccess = 0;
		u16 accessCount = 0;
		u16 liveOutputs = 0;
		// bit per texture slot
		u16 writeMask = 0;
		u16 storeMask = 0;
		u32 zoneSite = 0;
		bool resolves = false;
		bool resolveOnPass = false;
		bool multiRenderPass = false;
		bool folded = false;
		GraphResourceId foldSource = INVALID_GRAPH_RESOURCE;
		GraphResourceId foldTarget = INVALID_GRAPH_RESOURCE;
		RHI::TextureHandle resolveSource;
		RHI::TextureHandle resolveTarget;
		RHI::TextureHandle textures[MAX_PASS_ACCESSES];
		RHI::BufferHandle buffers[MAX_PASS_ACCESSES];

		RHI::StoreOp StoreOpFor(RHI::TextureHandle texture) const {
			for (u32 i = 0; i < MAX_PASS_ACCESSES; ++i) {
				if ((writeMask >> i & 1u) && textures[i] == texture) {
					return (storeMask >> i & 1u) ? RHI::StoreOp::Store : RHI::StoreOp::DontCare;
				}
			}
			return RHI::StoreOp::Store;
		}
	};

	// only on pass's last render pass using attachment's texture
	inline void SetFinalOps(GraphExecution& exec, const GraphPass& pass, RHI::RenderPassDesc::Attachment& attachment) {
		attachment.store = pass.StoreOpFor(attachment.texture);
		if (pass.resolveSource.IsValid() && pass.resolveSource == attachment.texture) {
			attachment.resolve = pass.resolveTarget;
			exec.resolveAttached = true;
		}
	}

	inline void SetFinalOps(const GraphPass& pass, RHI::RenderPassDesc::DepthAttachment& attachment) {
		attachment.store = pass.StoreOpFor(attachment.texture);
	}

	class SHALLTEAR_CORE_API RenderGraph {
	public:
		RenderGraph();

		void Begin(RHI::Device* device);

		void DestroyPool();

		GraphResourceId Import(RHI::TextureHandle texture, bool sink = false,
							   RHI::ResourceState finalState = RHI::ResourceState::Undefined);
		GraphResourceId CreateTransient(const RHI::TextureDesc& desc);
		void AddUsage(GraphResourceId transient, RHI::TextureUsage usage);
		GraphResourceId CreateVirtual(bool sink = false);
		GraphResourceId ImportBuffer(RHI::BufferHandle buffer, bool sink = false);

		void AddPass(const char* name, u32 zoneSite, PassRecordFn record, const PassWork& work);
		// done on source's last writer when allowed by that pass
		void AddResolve(const char* name, u32 zoneSite, GraphResourceId source, GraphResourceId target, const PassWork& work);
		// recorder must then call SetFinalOps on its color attachment
		void AllowResolveOnPass();
		// recorder splits into multiple render passes reusing its attachments
		void MarkMultiRenderPass();
		void Read(GraphResourceId resource, RHI::ResourceState state);
		void Write(GraphResourceId resource, RHI::ResourceState state);
		// whole resource written, prior content unused
		void WriteWhole(GraphResourceId resource, RHI::ResourceState state);

		void Compile();

		void Execute(GraphExecution& exec);

		u32 GetPassCount() const { return static_cast<u32>(_passes.size()); }
		u32 GetPoolSize() const { return static_cast<u32>(_pool.size()); }
		u32 GetPoolCreatesThisFrame() const { return _poolCreatesThisFrame; }
		u32 GetExecutedPassCount() const { return _executedPasses; }
		u32 GetCulledPassCount() const { return _culledPasses; }
		u32 GetFoldedPassCount() const { return _foldedPasses; }
		const GraphPass& GetPass(u32 index) const { return _passes[index]; }
		bool IsPassLive(u32 index) const { return _passes[index].liveOutputs > 0; }
		bool IsPassFolded(u32 index) const { return _passes[index].folded; }
		const GraphResource& GetResource(GraphResourceId id) const { return _resources[id]; }
		const GraphAccess& GetAccess(u32 index) const { return _accesses[index]; }
		RHI::BufferHandle GetAccessBuffer(u32 index) const {
			const GraphResource& resource = _resources[_accesses[index].resource];
			return resource.kind == GraphResourceKind::Buffer ? resource.buffer : RHI::BufferHandle{};
		}
		RHI::TextureHandle GetAccessTexture(u32 index) const {
			const GraphResource& resource = _resources[_accesses[index].resource];
			return resource.kind == GraphResourceKind::Imported ? resource.texture : RHI::TextureHandle{};
		}

		static constexpr u32 TRANSIENT_IDLE_FRAMES = 120;

		void SetCullingDisabled(bool disabled) { _cullingDisabled = disabled; }
	private:
		void FoldResolves();
		void DeriveLoadsAndStores();
		void DeriveMemorylessTransients();

		struct PoolEntry {
			RHI::TextureDesc desc;
			RHI::TextureHandle texture;
			i32 lastPassThisFrame = -1;
			u32 idleFrames = 0;
		};

		RHI::Device* _device = nullptr;
		Vector<PoolEntry> _pool;
		u32 _poolCreatesThisFrame = 0;
		Vector<GraphResource> _resources;
		Vector<GraphPass> _passes;
		Vector<GraphAccess> _accesses;
		Vector<i32> _sinkLastWriter;
		Vector<GraphResourceId> _deadResources;
		u32 _executedPasses = 0;
		u32 _culledPasses = 0;
		u32 _foldedPasses = 0;
		bool _cullingDisabled = false;
	};

	// last frame's graph, valid until next RenderAll
	SHALLTEAR_CORE_API const RenderGraph* GetFrameGraph();

} // namespace Shalltear::GraphicsInternal
