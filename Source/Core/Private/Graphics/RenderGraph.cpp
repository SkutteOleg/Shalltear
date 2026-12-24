#include "Graphics/RenderGraph.h"

#include "Shalltear/Core/Assert.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Profiler.h"

namespace Shalltear::GraphicsInternal {

	namespace {

		bool IsWriteOnlyState(RHI::ResourceState state) {
			switch (state) {
			case RHI::ResourceState::RenderTarget:
			case RHI::ResourceState::DepthWrite:
			case RHI::ResourceState::TransferDst:
				return true;
			default:
				return false;
			}
		}

		bool IsWritableState(RHI::ResourceState state) {
			return IsWriteOnlyState(state) || state == RHI::ResourceState::UnorderedAccess;
		}

		bool SameImageShape(const RHI::TextureDesc& a, const RHI::TextureDesc& b) {
			return a.size == b.size && a.format == b.format && a.usage == b.usage &&
				   a.mipLevels == b.mipLevels && a.samples == b.samples &&
				   a.arrayLayers == b.arrayLayers && a.depth == b.depth &&
				   RHI::ResolveTextureDimension(a) == RHI::ResolveTextureDimension(b);
		}

		bool SameImage(const RHI::TextureDesc& a, const RHI::TextureDesc& b) {
			return SameImageShape(a, b) && a.memoryless == b.memoryless;
		}

#if defined(SHALLTEAR_CONFIG_RELEASE)
#define SLT_GRAPH_PASS_ZONE(site) ((void)(site))
#else
#define SLT_GRAPH_PASS_ZONE(site) ::Shalltear::Profiler::ScopedZone sltGraphPassZone(site)
#endif

		void RecordResolve(GraphExecution& exec, const GraphPass& pass) {
			exec.cmd->ResolveTexture(pass.textures[0], pass.textures[1]);
		}

		bool IsTexture(const GraphResource& resource) {
			return resource.kind == GraphResourceKind::Imported || resource.kind == GraphResourceKind::Transient;
		}

	} // anonymous namespace

	RenderGraph::RenderGraph()
		: _resources{GetMemoryResource(MemTag::Graphics)},
		  _passes{GetMemoryResource(MemTag::Graphics)},
		  _accesses{GetMemoryResource(MemTag::Graphics)},
		  _sinkLastWriter{GetMemoryResource(MemTag::Graphics)},
		  _deadResources{GetMemoryResource(MemTag::Graphics)},
		  _pool{GetMemoryResource(MemTag::Graphics)} {
	}

	void RenderGraph::Begin(RHI::Device* device) {
		_device = device;

		for (size_t i = _pool.size(); i > 0; --i) {
			PoolEntry& entry = _pool[i - 1];
			entry.lastPassThisFrame = -1;
			if (++entry.idleFrames <= TRANSIENT_IDLE_FRAMES) {
				continue;
			}
			if (_device && entry.texture.IsValid()) {
				_device->DestroyResource(entry.texture);
			}
			_pool[i - 1] = _pool.back();
			_pool.pop_back();
		}
		_poolCreatesThisFrame = 0;

		_resources.clear();
		_passes.clear();
		_accesses.clear();
		_sinkLastWriter.clear();
		_deadResources.clear();
		_executedPasses = 0;
		_culledPasses = 0;
		_foldedPasses = 0;
	}

	GraphResourceId RenderGraph::Import(RHI::TextureHandle texture, bool sink, RHI::ResourceState finalState) {
		SLT_CORE_ASSERT_MSG(texture.IsValid(), "an invalid texture imported into the graph");
		for (GraphResourceId id = 0; id < static_cast<GraphResourceId>(_resources.size()); ++id) {
			GraphResource& existing = _resources[id];
			if (existing.kind != GraphResourceKind::Imported || !(existing.texture == texture)) {
				continue;
			}
			existing.sink = existing.sink || sink;
			if (finalState != RHI::ResourceState::Undefined) {
				SLT_CORE_ASSERT_MSG(existing.finalState == RHI::ResourceState::Undefined || existing.finalState == finalState,
									"1 texture imported twice asking for 2 different final states");
				existing.finalState = finalState;
			}
			return id;
		}
		GraphResource resource;
		resource.kind = GraphResourceKind::Imported;
		resource.sink = sink;
		resource.texture = texture;
		resource.finalState = finalState;
		_resources.push_back(resource);
		return static_cast<GraphResourceId>(_resources.size() - 1);
	}

	GraphResourceId RenderGraph::CreateTransient(const RHI::TextureDesc& desc) {
		GraphResource resource;
		resource.kind = GraphResourceKind::Transient;
		resource.desc = desc;
		_resources.push_back(resource);
		return static_cast<GraphResourceId>(_resources.size() - 1);
	}

	void RenderGraph::AddUsage(GraphResourceId transient, RHI::TextureUsage usage) {
		SLT_CORE_ASSERT_MSG(transient < _resources.size() && _resources[transient].kind == GraphResourceKind::Transient,
							"a usage added to a texture the graph doesn't create");
		_resources[transient].desc.usage = _resources[transient].desc.usage | usage;
	}

	void RenderGraph::DestroyPool() {
		if (_device) {
			for (PoolEntry& entry : _pool) {
				if (entry.texture.IsValid()) {
					_device->DestroyResource(entry.texture);
				}
			}
		}
		_pool.clear();
	}

	GraphResourceId RenderGraph::ImportBuffer(RHI::BufferHandle buffer, bool sink) {
		SLT_CORE_ASSERT_MSG(buffer.IsValid(), "an invalid buffer imported into the graph");
		for (GraphResourceId id = 0; id < static_cast<GraphResourceId>(_resources.size()); ++id) {
			GraphResource& existing = _resources[id];
			if (existing.kind == GraphResourceKind::Buffer && existing.buffer == buffer) {
				existing.sink = existing.sink || sink;
				return id;
			}
		}
		GraphResource resource;
		resource.kind = GraphResourceKind::Buffer;
		resource.sink = sink;
		resource.buffer = buffer;
		_resources.push_back(resource);
		return static_cast<GraphResourceId>(_resources.size() - 1);
	}

	GraphResourceId RenderGraph::CreateVirtual(bool sink) {
		GraphResource resource;
		resource.kind = GraphResourceKind::Virtual;
		resource.sink = sink;
		_resources.push_back(resource);
		return static_cast<GraphResourceId>(_resources.size() - 1);
	}

	void RenderGraph::AddPass(const char* name, u32 zoneSite, PassRecordFn record, const PassWork& work) {
		SLT_CORE_ASSERT_MSG(record != nullptr, "a pass needs a recorder");
		GraphPass pass;
		pass.name = name;
		pass.zoneSite = zoneSite;
		pass.record = record;
		pass.work = work;
		pass.firstAccess = static_cast<u16>(_accesses.size());
		_passes.push_back(pass);
	}

	void RenderGraph::AddResolve(const char* name, u32 zoneSite, GraphResourceId source, GraphResourceId target, const PassWork& work) {
		AddPass(name, zoneSite, &RecordResolve, work);
		_passes.back().resolves = true;
		Read(source, RHI::ResourceState::TransferSrc);
		WriteWhole(target, RHI::ResourceState::TransferDst);
	}

	void RenderGraph::AllowResolveOnPass() {
		SLT_CORE_ASSERT_MSG(!_passes.empty(), "AllowResolveOnPass before any AddPass");
		_passes.back().resolveOnPass = true;
	}

	void RenderGraph::MarkMultiRenderPass() {
		SLT_CORE_ASSERT_MSG(!_passes.empty(), "MarkMultiRenderPass before any AddPass");
		_passes.back().multiRenderPass = true;
	}

	void RenderGraph::Read(GraphResourceId resource, RHI::ResourceState state) {
		SLT_CORE_ASSERT_MSG(!_passes.empty(), "Read before any AddPass");
		SLT_CORE_ASSERT_MSG(resource < _resources.size(), "Read of a resource that was never declared");
		SLT_CORE_ASSERT_MSG(!IsWriteOnlyState(state), "a read declared in a write-only state");
		GraphPass& pass = _passes.back();
		SLT_CORE_ASSERT_MSG(pass.accessCount < MAX_PASS_ACCESSES || _resources[resource].kind == GraphResourceKind::Buffer,
							"a pass declared a non-buffer resource past its {} slots. Declare textures before buffers", MAX_PASS_ACCESSES);
		_accesses.push_back(GraphAccess{resource, state, false});
		++pass.accessCount;
	}

	void RenderGraph::Write(GraphResourceId resource, RHI::ResourceState state) {
		SLT_CORE_ASSERT_MSG(!_passes.empty(), "Write before any AddPass");
		SLT_CORE_ASSERT_MSG(resource < _resources.size(), "Write to a resource that was never declared");
		SLT_CORE_ASSERT_MSG(_resources[resource].kind == GraphResourceKind::Virtual || IsWritableState(state),
							"a write declared in a state no writer can produce");
		GraphPass& pass = _passes.back();
		SLT_CORE_ASSERT_MSG(pass.accessCount < MAX_PASS_ACCESSES || _resources[resource].kind == GraphResourceKind::Buffer,
							"a pass declared a non-buffer resource past its {} slots. Declare textures before buffers", MAX_PASS_ACCESSES);
		_accesses.push_back(GraphAccess{resource, state, true});
		++pass.accessCount;
		++pass.liveOutputs;
	}

	void RenderGraph::WriteWhole(GraphResourceId resource, RHI::ResourceState state) {
		Write(resource, state);
		_accesses.back().whole = true;
	}

	void RenderGraph::FoldResolves() {
		for (u32 resolveIndex = 0; resolveIndex < _passes.size(); ++resolveIndex) {
			GraphPass& resolve = _passes[resolveIndex];
			if (!resolve.resolves || resolve.liveOutputs == 0) {
				continue;
			}
			const GraphResourceId source = _accesses[resolve.firstAccess].resource;
			const GraphResourceId target = _accesses[resolve.firstAccess + 1].resource;
			for (u32 writerIndex = resolveIndex; writerIndex-- > 0;) {
				GraphPass& writer = _passes[writerIndex];
				if (writer.liveOutputs == 0) {
					continue;
				}
				bool drawsSource = false;
				bool touchesSource = false;
				bool touchesTarget = false;
				for (u16 i = 0; i < writer.accessCount; ++i) {
					const GraphAccess& access = _accesses[writer.firstAccess + i];
					touchesTarget = touchesTarget || access.resource == target;
					if (access.resource == source) {
						touchesSource = true;
						drawsSource = drawsSource || (access.write && access.state == RHI::ResourceState::RenderTarget);
					}
				}
				if (!touchesSource && !touchesTarget) {
					continue;
				}
				if (writer.resolveOnPass && drawsSource && !touchesTarget && writer.foldTarget == INVALID_GRAPH_RESOURCE) {
					writer.foldSource = source;
					writer.foldTarget = target;
					resolve.folded = true;
				}
				break;
			}
		}
	}

	void RenderGraph::DeriveLoadsAndStores() {
		auto runs = [](const GraphPass& pass) { return pass.liveOutputs > 0 && !pass.folded; };
		for (GraphResource& resource : _resources) {
			resource.defined = resource.kind == GraphResourceKind::Imported;
		}
		for (GraphPass& pass : _passes) {
			if (!runs(pass)) {
				continue;
			}
			for (u16 i = 0; i < pass.accessCount; ++i) {
				GraphAccess& access = _accesses[pass.firstAccess + i];
				const GraphResource& resource = _resources[access.resource];
				access.loads = IsTexture(resource) && resource.defined && !access.whole;
			}
			for (u16 i = 0; i < pass.accessCount; ++i) {
				const GraphAccess& access = _accesses[pass.firstAccess + i];
				_resources[access.resource].defined = _resources[access.resource].defined || access.write;
			}
			if (pass.foldTarget != INVALID_GRAPH_RESOURCE) {
				_resources[pass.foldTarget].defined = true;
			}
		}

		for (u32 passIndex = 0; passIndex < _passes.size(); ++passIndex) {
			GraphPass& pass = _passes[passIndex];
			pass.writeMask = 0;
			pass.storeMask = 0;
			if (!runs(pass)) {
				continue;
			}
			for (u16 i = 0; i < pass.accessCount; ++i) {
				GraphAccess& access = _accesses[pass.firstAccess + i];
				const GraphResource& resource = _resources[access.resource];
				access.stores = false;
				if (!access.write || !IsTexture(resource)) {
					continue;
				}
				bool needed = resource.kind == GraphResourceKind::Imported;
				for (u32 laterIndex = passIndex + 1; laterIndex < _passes.size(); ++laterIndex) {
					const GraphPass& later = _passes[laterIndex];
					if (!runs(later)) {
						continue;
					}
					bool touched = false;
					bool overwritten = true;
					for (u16 j = 0; j < later.accessCount; ++j) {
						const GraphAccess& next = _accesses[later.firstAccess + j];
						if (next.resource != access.resource) {
							continue;
						}
						touched = true;
						overwritten = overwritten && next.write && next.whole;
					}
					if (touched) {
						needed = !overwritten;
						break;
					}
				}
				access.stores = needed;
				if (i < MAX_PASS_ACCESSES) {
					pass.writeMask = static_cast<u16>(pass.writeMask | (1u << i));
					pass.storeMask = static_cast<u16>(pass.storeMask | (needed ? 1u << i : 0u));
				}
			}
		}
	}

	void RenderGraph::DeriveMemorylessTransients() {
		auto runs = [](const GraphPass& pass) { return pass.liveOutputs > 0 && !pass.folded; };
		for (GraphResourceId id = 0; id < static_cast<GraphResourceId>(_resources.size()); ++id) {
			GraphResource& resource = _resources[id];
			if (resource.kind != GraphResourceKind::Transient || resource.firstPass < 0) {
				continue;
			}
			const RHI::TextureDesc& desc = resource.desc;
			const bool candidate = HasFlag(desc.usage, RHI::TextureUsage::DepthStencil) ||
								   (HasFlag(desc.usage, RHI::TextureUsage::RenderTarget) && desc.samples > 1);
			if (!candidate || desc.mipLevels != 1 || desc.depth != 1 || desc.swizzle != RHI::TextureSwizzle::Identity) {
				continue;
			}
			bool touched = false;
			bool memoryless = true;
			for (const GraphPass& pass : _passes) {
				if (!runs(pass)) {
					continue;
				}
				if (pass.foldTarget == id) {
					memoryless = false;
					break;
				}
				for (u16 i = 0; i < pass.accessCount; ++i) {
					const GraphAccess& access = _accesses[pass.firstAccess + i];
					if (access.resource != id) {
						continue;
					}
					touched = true;
					const bool attachmentWrite = access.write && (access.state == RHI::ResourceState::RenderTarget ||
																  access.state == RHI::ResourceState::DepthWrite);
					if (pass.multiRenderPass || !attachmentWrite || access.loads || access.stores) {
						memoryless = false;
						break;
					}
				}
				if (!memoryless) {
					break;
				}
			}
			if (touched && memoryless) {
				resource.desc.memoryless = true;
			}
		}
	}

	void RenderGraph::Compile() {
		for (const GraphPass& pass : _passes) {
			SLT_CORE_ASSERT_MSG(pass.liveOutputs > 0,
								"a pass declared no output. Name what it produces (a virtual resource if the graph doesn't own it)");
		}

		for (GraphResource& resource : _resources) {
			resource.refCount = resource.sink ? 1u : 0u;
		}
		for (const GraphAccess& access : _accesses) {
			if (!access.write) {
				++_resources[access.resource].refCount;
			}
		}

		if (!_cullingDisabled) {
			for (GraphResourceId id = 0; id < static_cast<GraphResourceId>(_resources.size()); ++id) {
				if (_resources[id].refCount == 0) {
					_deadResources.push_back(id);
				}
			}
			while (!_deadResources.empty()) {
				GraphResourceId dead = _deadResources.back();
				_deadResources.pop_back();
				for (GraphPass& pass : _passes) {
					if (pass.liveOutputs == 0) {
						continue;
					}
					bool writesDead = false;
					for (u16 i = 0; i < pass.accessCount; ++i) {
						const GraphAccess& access = _accesses[pass.firstAccess + i];
						if (access.write && access.resource == dead) {
							writesDead = true;
							break;
						}
					}
					if (!writesDead) {
						continue;
					}
					--pass.liveOutputs;
					if (pass.liveOutputs > 0) {
						continue;
					}
					for (u16 i = 0; i < pass.accessCount; ++i) {
						const GraphAccess& access = _accesses[pass.firstAccess + i];
						if (access.write) {
							continue;
						}
						GraphResource& source = _resources[access.resource];
						SLT_CORE_ASSERT(source.refCount > 0);
						if (--source.refCount == 0) {
							_deadResources.push_back(access.resource);
						}
					}
				}
			}
		}

		FoldResolves();

		_sinkLastWriter.assign(_resources.size(), -1);
		for (u32 passIndex = 0; passIndex < _passes.size(); ++passIndex) {
			const GraphPass& pass = _passes[passIndex];
			if (pass.liveOutputs == 0) {
				continue;
			}
			for (u16 i = 0; i < pass.accessCount; ++i) {
				const GraphAccess& access = _accesses[pass.firstAccess + i];
				const GraphResource& resource = _resources[access.resource];
				if (access.write && resource.sink && resource.kind == GraphResourceKind::Imported &&
					resource.finalState != RHI::ResourceState::Undefined) {
					_sinkLastWriter[access.resource] = static_cast<i32>(passIndex);
				}
			}
		}

		for (u32 passIndex = 0; passIndex < _passes.size(); ++passIndex) {
			const GraphPass& pass = _passes[passIndex];
			if (pass.liveOutputs == 0) {
				continue;
			}
			for (u16 i = 0; i < pass.accessCount; ++i) {
				GraphResource& resource = _resources[_accesses[pass.firstAccess + i].resource];
				if (resource.firstPass < 0) {
					resource.firstPass = static_cast<i32>(passIndex);
				}
				resource.lastPass = static_cast<i32>(passIndex);
			}
			if (pass.foldTarget != INVALID_GRAPH_RESOURCE) {
				GraphResource& target = _resources[pass.foldTarget];
				if (target.firstPass < 0 || target.firstPass > static_cast<i32>(passIndex)) {
					target.firstPass = static_cast<i32>(passIndex);
				}
			}
		}

		DeriveLoadsAndStores();
		DeriveMemorylessTransients();

		for (;;) {
			GraphResource* next = nullptr;
			for (GraphResource& resource : _resources) {
				if (resource.kind != GraphResourceKind::Transient || resource.firstPass < 0 ||
					resource.texture.IsValid()) {
					continue;
				}
				if (!next || resource.firstPass < next->firstPass) {
					next = &resource;
				}
			}
			if (!next) {
				break;
			}
			PoolEntry* claimed = nullptr;
			for (PoolEntry& entry : _pool) {
				if (entry.lastPassThisFrame < next->firstPass && SameImage(entry.desc, next->desc)) {
					claimed = &entry;
					break;
				}
			}
			if (!claimed) {
				SLT_CORE_ASSERT(_device != nullptr);
				for (PoolEntry& entry : _pool) {
					if (entry.lastPassThisFrame < 0 && SameImageShape(entry.desc, next->desc)) {
						if (entry.texture.IsValid()) {
							_device->DestroyResource(entry.texture);
						}
						entry.desc = next->desc;
						entry.texture = _device->CreateTextureResource(next->desc);
						claimed = &entry;
						++_poolCreatesThisFrame;
						break;
					}
				}
			}
			if (!claimed) {
				SLT_CORE_ASSERT(_device != nullptr);
				PoolEntry entry;
				entry.desc = next->desc;
				entry.texture = _device->CreateTextureResource(next->desc);
				_pool.push_back(entry);
				claimed = &_pool.back();
				++_poolCreatesThisFrame;
			}
			claimed->lastPassThisFrame = next->lastPass;
			claimed->idleFrames = 0;
			next->texture = claimed->texture;
		}

		for (GraphPass& pass : _passes) {
			if (pass.liveOutputs == 0) {
				continue;
			}
			for (u16 i = 0; i < pass.accessCount; ++i) {
				GraphAccess& access = _accesses[pass.firstAccess + i];
				GraphResource& resource = _resources[access.resource];
				access.unorderedBarrier = false;
				if (resource.kind != GraphResourceKind::Buffer) {
					continue;
				}
				if (access.state == RHI::ResourceState::UnorderedAccess) {
					const bool afterUnordered = resource.lastState == RHI::ResourceState::UnorderedAccess &&
												(resource.lastWrite || access.write);
					access.unorderedBarrier = !resource.accessed || afterUnordered;
				}
				resource.accessed = true;
				resource.lastState = access.state;
				resource.lastWrite = access.write;
			}
		}

		for (GraphPass& pass : _passes) {
			if (pass.liveOutputs == 0) {
				++_culledPasses;
				continue;
			}
			const u16 slots = static_cast<u16>(pass.accessCount < MAX_PASS_ACCESSES ? pass.accessCount : MAX_PASS_ACCESSES);
			for (u16 i = 0; i < slots; ++i) {
				const GraphResource& resource = _resources[_accesses[pass.firstAccess + i].resource];
				const bool buffer = resource.kind == GraphResourceKind::Buffer;
				pass.textures[i] = buffer ? RHI::TextureHandle{} : resource.texture;
				pass.buffers[i] = buffer ? resource.buffer : RHI::BufferHandle{};
			}
			if (pass.foldTarget != INVALID_GRAPH_RESOURCE) {
				pass.resolveSource = _resources[pass.foldSource].texture;
				pass.resolveTarget = _resources[pass.foldTarget].texture;
			}
		}
	}

	void RenderGraph::Execute(GraphExecution& exec) {
		SLT_CORE_ASSERT(exec.cmd != nullptr);
		RHI::CommandList& cmd = *exec.cmd;

		for (u32 passIndex = 0; passIndex < _passes.size(); ++passIndex) {
			GraphPass& pass = _passes[passIndex];
			if (pass.liveOutputs == 0) {
				continue;
			}
			if (pass.folded) {
				++_foldedPasses;
			} else {
				SLT_GRAPH_PASS_ZONE(pass.zoneSite);
				cmd.Breadcrumb(pass.name);
				for (u16 i = 0; i < pass.accessCount; ++i) {
					const GraphAccess& access = _accesses[pass.firstAccess + i];
					const GraphResource& resource = _resources[access.resource];
					if (resource.kind == GraphResourceKind::Virtual) {
						continue;
					}
					if (resource.kind == GraphResourceKind::Buffer) {
						cmd.TransitionBuffer(resource.buffer, access.state);
						if (access.unorderedBarrier) {
							cmd.UnorderedAccessBarrier(resource.buffer);
						}
						continue;
					}
					cmd.TransitionTexture(pass.textures[i], access.state);
				}
				if (pass.resolveTarget.IsValid()) {
					cmd.TransitionTexture(pass.resolveTarget, RHI::ResourceState::RenderTarget);
				}
				exec.resolveSource = pass.resolveSource;
				exec.resolveTarget = pass.resolveTarget;
				exec.resolveAttached = false;
				pass.record(exec, pass);
				exec.resolveSource = {};
				exec.resolveTarget = {};
				if (pass.resolveTarget.IsValid() && !exec.resolveAttached) {
					cmd.TransitionTexture(pass.resolveSource, RHI::ResourceState::TransferSrc);
					cmd.TransitionTexture(pass.resolveTarget, RHI::ResourceState::TransferDst);
					cmd.ResolveTexture(pass.resolveSource, pass.resolveTarget);
				}
				++_executedPasses;
			}

			for (u16 i = 0; i < pass.accessCount; ++i) {
				const GraphResourceId id = _accesses[pass.firstAccess + i].resource;
				if (_sinkLastWriter[id] >= 0 && static_cast<i32>(passIndex) >= _sinkLastWriter[id]) {
					cmd.TransitionTexture(_resources[id].texture, _resources[id].finalState);
				}
			}
		}
	}

} // namespace Shalltear::GraphicsInternal
