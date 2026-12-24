#include "Graphics/Metal/MetalInternal.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace Shalltear::RHI {

	namespace {

		CommandAudit* _audit = nullptr;

		bool LayoutMatches(const BoundSet& bound, const PipelineResource& pipeline, u32 set) {
			return bound.layoutHash == pipeline.setLayoutHash[set] && bound.pushConstantSize == pipeline.pushConstantSize;
		}

		void NoteBoundSet(CommandListImpl& list, const PipelineResource& pipeline, u32 set) {
			BoundSet* sets = list.boundSets[pipeline.isCompute ? 1u : 0u];
			for (u32 lower = 0; lower < set; ++lower) {
				if (!LayoutMatches(sets[lower], pipeline, lower)) {
					sets[lower] = {pipeline.setLayoutHash[lower], pipeline.pushConstantSize, false};
				}
			}
			if (!LayoutMatches(sets[set], pipeline, set)) {
				std::fill(sets + set + 1, sets + TABLE_SET, BoundSet{});
			}
			sets[set] = {pipeline.setLayoutHash[set], pipeline.pushConstantSize, true};
			list.setsChecked = false;
		}

		bool HasSets(DeviceImpl& d, CommandListImpl& list) {
			if (list.setsChecked) {
				return true;
			}
			if (list.boundPipelineIndex == 0) {
				return false;
			}
			PipelineResource& pipeline = d.pipelines.slots[list.boundPipelineIndex].resource;
			const BoundSet* sets = list.boundSets[pipeline.isCompute ? 1u : 0u];
			bool compatible = true;
			for (u32 set = 0; set < std::min(pipeline.setCount, TABLE_SET); ++set) {
				compatible = compatible && LayoutMatches(sets[set], pipeline, set);
				if (pipeline.bindings.OfSet(set).empty() || (compatible && sets[set].bound)) {
					continue;
				}
				if (!pipeline.skipWarned) {
					pipeline.skipWarned = true;
					SLT_LOG_WARN("Graphics", "work with '{}' skipped (set {} isn't bound)", pipeline.debugName, set);
				}
				return false;
			}
			list.setsChecked = true;
			return true;
		}

		MTLLoadAction ToMetalLoadAction(LoadOp op) {
			switch (op) {
			case LoadOp::Load:
				return MTLLoadActionLoad;
			case LoadOp::Clear:
				return MTLLoadActionClear;
			case LoadOp::DontCare:
				break;
			}
			return MTLLoadActionDontCare;
		}

		MTLStoreAction ToMetalStoreAction(StoreOp op, bool hasResolve) {
			if (hasResolve) {
				return op == StoreOp::Store ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve;
			}
			return op == StoreOp::Store ? MTLStoreActionStore : MTLStoreActionDontCare;
		}

		id<MTLBlitCommandEncoder> EnsureBlitEncoder(CommandListImpl& impl) {
			if (impl.computeEncoder) {
				[impl.computeEncoder endEncoding];
				impl.computeEncoder = nil;
				impl.computePipelineApplied = false;
			}
			if (!impl.blitEncoder && impl.commandBuffer) {
				impl.blitEncoder = [impl.commandBuffer blitCommandEncoder];
			}
			return impl.blitEncoder;
		}

		void CollectEncoderResources(const DeviceImpl& d, CommandListImpl& cl, const TransientSetEntry& entry,
									 __unsafe_unretained id<MTLResource> (&readBatch)[TransientSetWriter::MAX_WRITES], u32& readCount,
									 __unsafe_unretained id<MTLResource> (&rwBatch)[TransientSetWriter::MAX_WRITES], u32& rwCount) {
			readCount = 0;
			rwCount = 0;
			for (u32 i = 0; i < entry.writeCount; ++i) {
				const ResolvedWrite& w = entry.writes[i];
				if (!w.resource) {
					continue;
				}
				if (w.residentSinceEpoch != 0 && w.residentSinceEpoch <= cl.encoderResidentEpoch &&
					w.residentRemovalEpoch == d.residentRemovalEpoch) {
					continue;
				}
				const void* ptr = (__bridge const void*)w.resource;
				bool found = false;
				bool needsUse = true;
				for (CommandListImpl::EncoderResidentEntry& seen : cl.encoderUsedResources) {
					if (seen.resource == ptr) {
						found = true;
						if ((seen.usage & w.usage) == w.usage) {
							needsUse = false;
						} else {
							seen.usage |= w.usage;
						}
						break;
					}
				}
				if (!needsUse) {
					continue;
				}
				if (!found) {
					cl.encoderUsedResources.push_back({ptr, w.usage});
				}
				if ((w.usage & MTLResourceUsageWrite) != 0) {
					rwBatch[rwCount++] = w.resource;
				} else {
					readBatch[readCount++] = w.resource;
				}
			}
		}

		void BindTransientSetToRender(DeviceImpl& d, CommandListImpl& cl, u32 setIndex, TransientSet set) {
			FrameContext& frame = d.frames[d.frameIndex];
			if (set.opaque == 0 || set.opaque > frame.transientSets.size()) {
				return;
			}
			id<MTLRenderCommandEncoder> encoder = cl.renderEncoder;
			const TransientSetEntry& entry = frame.transientSets[static_cast<size_t>(set.opaque - 1)];
			const MTLRenderStages stages = MTLRenderStageVertex | MTLRenderStageFragment;
			__unsafe_unretained id<MTLResource> readBatch[TransientSetWriter::MAX_WRITES];
			__unsafe_unretained id<MTLResource> rwBatch[TransientSetWriter::MAX_WRITES];
			u32 readCount = 0;
			u32 rwCount = 0;
			CollectEncoderResources(d, cl, entry, readBatch, readCount, rwBatch, rwCount);
			if (readCount > 0) {
				[encoder useResources:readBatch count:readCount usage:MTLResourceUsageRead stages:stages];
			}
			if (rwCount > 0) {
				[encoder useResources:rwBatch count:rwCount usage:MTLResourceUsageRead | MTLResourceUsageWrite stages:stages];
			}
			if (entry.argBuffer) {
				[encoder setVertexBuffer:entry.argBuffer offset:static_cast<NSUInteger>(entry.argOffset) atIndex:setIndex];
			}
#if TARGET_OS_SIMULATOR
			id<MTLBuffer> fragBuffer = entry.fragArgBuffer ? entry.fragArgBuffer : entry.argBuffer;
			const u64 fragOffset = entry.fragArgBuffer ? entry.fragArgOffset : entry.argOffset;
			if (fragBuffer) {
				[encoder setFragmentBuffer:fragBuffer offset:static_cast<NSUInteger>(fragOffset) atIndex:setIndex];
			}
#else
			if (entry.argBuffer) {
				[encoder setFragmentBuffer:entry.argBuffer offset:static_cast<NSUInteger>(entry.argOffset) atIndex:setIndex];
			}
#endif
		}

		void BindTransientSetToCompute(DeviceImpl& d, CommandListImpl& cl, u32 setIndex, TransientSet set) {
			FrameContext& frame = d.frames[d.frameIndex];
			if (set.opaque == 0 || set.opaque > frame.transientSets.size()) {
				return;
			}
			id<MTLComputeCommandEncoder> encoder = cl.computeEncoder;
			const TransientSetEntry& entry = frame.transientSets[static_cast<size_t>(set.opaque - 1)];
			__unsafe_unretained id<MTLResource> readBatch[TransientSetWriter::MAX_WRITES];
			__unsafe_unretained id<MTLResource> rwBatch[TransientSetWriter::MAX_WRITES];
			u32 readCount = 0;
			u32 rwCount = 0;
			CollectEncoderResources(d, cl, entry, readBatch, readCount, rwBatch, rwCount);
			if (readCount > 0) {
				[encoder useResources:readBatch count:readCount usage:MTLResourceUsageRead];
			}
			if (rwCount > 0) {
				[encoder useResources:rwBatch count:rwCount usage:MTLResourceUsageRead | MTLResourceUsageWrite];
			}
			if (entry.argBuffer) {
				[encoder setBuffer:entry.argBuffer offset:static_cast<NSUInteger>(entry.argOffset) atIndex:setIndex];
			}
		}

		id<MTLComputeCommandEncoder> EnsureComputeEncoder(CommandListImpl& impl) {
			DeviceImpl& d = *impl.device;
			if (impl.blitEncoder) {
				[impl.blitEncoder endEncoding];
				impl.blitEncoder = nil;
			}
			const bool created = impl.computeEncoder == nil;
			if (created && impl.commandBuffer) {
				impl.computeEncoder = [impl.commandBuffer computeCommandEncoder];
				d.MakeGlobalResourcesResident(impl.computeEncoder);
				impl.encoderResidentEpoch = d.residentEpoch;
				impl.encoderUsedResources.clear();
				impl.computePipelineApplied = false;
			}
			if (impl.computeEncoder && !impl.computePipelineApplied && impl.boundPipelineIndex != 0) {
				PipelineResource& pipeline = d.pipelines.slots[impl.boundPipelineIndex].resource;
				if (pipeline.isCompute && pipeline.computeState) {
					[impl.computeEncoder setComputePipelineState:pipeline.computeState];
					if (pipeline.bindsTable && d.table.buffer) {
						[impl.computeEncoder setBuffer:d.table.buffer offset:0 atIndex:TABLE_SET];
					}
					for (u32 s = 0; s < TABLE_SET; ++s) {
						if (impl.computeSets[s].IsValid()) {
							BindTransientSetToCompute(d, impl, s, impl.computeSets[s]);
						}
					}
					if (impl.computePushSize > 0) {
						[impl.computeEncoder setBytes:impl.computePushData length:impl.computePushSize atIndex:PUSH_CONSTANT_BUFFER_INDEX];
					}
					impl.computePipelineApplied = true;
				}
			}
			return impl.computeEncoder;
		}

		bool BoundForCompute(const DeviceImpl& d, const CommandListImpl& impl) {
			return impl.boundPipelineIndex != 0 && d.pipelines.slots[impl.boundPipelineIndex].resource.isCompute;
		}

	} // anonymous namespace

	void SetCommandAudit(CommandAudit* audit) {
		_audit = audit;
	}

	void EndActiveNonRenderEncoder(CommandListImpl& impl) {
		if (impl.computeEncoder) {
			[impl.computeEncoder endEncoding];
			impl.computeEncoder = nil;
			impl.computePipelineApplied = false;
		}
		if (impl.blitEncoder) {
			[impl.blitEncoder endEncoding];
			impl.blitEncoder = nil;
		}
	}

	void CommandList::TransitionTexture(TextureHandle texture, ResourceState newState) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "barriers are illegal inside a render pass");
		TextureResource* resource = d.textures.Resolve(texture);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "TransitionTexture: stale handle");
			return;
		}
		resource->state = newState;
	}

	void CommandList::TransitionBuffer(BufferHandle buffer, ResourceState newState) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "barriers are illegal inside a render pass");
		BufferResource* resource = d.buffers.Resolve(buffer);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "TransitionBuffer: stale handle");
			return;
		}
		if (newState == ResourceState::UnorderedAccess) {
			++resource->contentVersion;
		}
		const ResourceState oldState = resource->state;
		resource->state = newState;
		if (d.lost) {
			return;
		}
		// ensure compute writes are visible to indirect arguments or subsequent reads
		if (oldState == ResourceState::UnorderedAccess && newState != ResourceState::UnorderedAccess && _impl->computeEncoder) {
			EndActiveNonRenderEncoder(*_impl);
		}
	}

	void CommandList::UnorderedAccessBarrier(BufferHandle buffer) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "barriers are illegal inside a render pass");
		BufferResource* resource = d.buffers.Resolve(buffer);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "UnorderedAccessBarrier: stale handle");
			return;
		}
		SLT_CORE_ASSERT_MSG(resource->state == ResourceState::UnorderedAccess,
							"an unordered access barrier on a buffer in another state. Transition it");
		++resource->contentVersion;
		if (d.lost) {
			return;
		}
		if (_impl->computeEncoder) {
			[_impl->computeEncoder memoryBarrierWithScope:MTLBarrierScopeBuffers];
		}
	}

	void CommandList::BeginRenderPass(const RenderPassDesc& desc) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "BeginRenderPass while a pass is open");
		if (_audit) {
			_audit->BeginRenderPass(desc);
		}

		@autoreleasepool {
			EndActiveNonRenderEncoder(*_impl);

			MTLRenderPassDescriptor* passDesc = [MTLRenderPassDescriptor renderPassDescriptor];
			u32 colorCount = 0;
			Vec2I area{};

			_impl->passColorCount = 0;
			_impl->passDepthFormat = Format::Unknown;
			_impl->passSamples = 1;

			for (const RenderPassDesc::Attachment& attachment : desc.colorAttachments) {
				TextureResource* resource = d.textures.Resolve(attachment.texture);
				if (!resource) {
					SLT_LOG_ERROR("Graphics", "BeginRenderPass: stale color attachment");
					return;
				}
				SLT_CORE_ASSERT_MSG(resource->state == ResourceState::RenderTarget, "color attachment must be in RenderTarget state");
				SLT_CORE_ASSERT_MSG(attachment.layer < resource->arrayLayers, "color attachment layer is out of range");
				_impl->passColorFormats[_impl->passColorCount++] = resource->format;
				_impl->passSamples = resource->samples;
				++resource->contentVersion;

				MTLRenderPassColorAttachmentDescriptor* colorAtt = passDesc.colorAttachments[colorCount++];
				colorAtt.texture = resource->texture;
				colorAtt.level = attachment.mip;
				colorAtt.slice = attachment.layer;
				colorAtt.loadAction = ToMetalLoadAction(attachment.load);
				colorAtt.clearColor = MTLClearColorMake(attachment.clearColor.r, attachment.clearColor.g, attachment.clearColor.b, attachment.clearColor.a);
				area = Vec2I{std::max(resource->size.x >> attachment.mip, 1), std::max(resource->size.y >> attachment.mip, 1)};

				bool hasResolve = false;
				if (attachment.resolve.IsValid()) {
					TextureResource* target = d.textures.Resolve(attachment.resolve);
					if (!target) {
						SLT_LOG_ERROR("Graphics", "BeginRenderPass: stale resolve attachment");
						return;
					}
					if (resource->samples <= 1 || target->samples != 1 || target->format != resource->format || target->size != area ||
						!HasFlag(target->usage, TextureUsage::RenderTarget)) {
						SLT_LOG_ERROR("Graphics", "BeginRenderPass: invalid resolve attachment");
						return;
					}
					SLT_CORE_ASSERT_MSG(target->state == ResourceState::RenderTarget, "resolve attachment must be in RenderTarget state");
					colorAtt.resolveTexture = target->texture;
					colorAtt.resolveLevel = 0;
					colorAtt.resolveSlice = 0;
					++target->contentVersion;
					hasResolve = true;
				}
				colorAtt.storeAction = ToMetalStoreAction(attachment.store, hasResolve);
			}

			if (desc.depth) {
				TextureResource* resource = d.textures.Resolve(desc.depth->texture);
				if (!resource) {
					SLT_LOG_ERROR("Graphics", "BeginRenderPass: stale depth attachment");
					return;
				}
				SLT_CORE_ASSERT_MSG(resource->state == ResourceState::DepthWrite, "depth attachment must be in DepthWrite state");
				SLT_CORE_ASSERT_MSG(desc.depth->layer < resource->arrayLayers, "depth attachment layer is out of range");

				passDesc.depthAttachment.texture = resource->texture;
				passDesc.depthAttachment.level = 0;
				passDesc.depthAttachment.slice = desc.depth->layer;
				passDesc.depthAttachment.loadAction = ToMetalLoadAction(desc.depth->load);
				passDesc.depthAttachment.storeAction = desc.depth->store == StoreOp::Store ? MTLStoreActionStore : MTLStoreActionDontCare;
				passDesc.depthAttachment.clearDepth = desc.depth->clearDepth;
				_impl->passDepthFormat = resource->format;
				++resource->contentVersion;
				if (colorCount == 0) {
					_impl->passSamples = resource->samples;
					area = resource->size;
				}
			}

			if (!d.lost && _impl->commandBuffer) {
				_impl->renderEncoder = [_impl->commandBuffer renderCommandEncoderWithDescriptor:passDesc];
				d.MakeGlobalResourcesResident(_impl->renderEncoder);
				_impl->encoderResidentEpoch = d.residentEpoch;
				_impl->encoderUsedResources.clear();
			}

			_impl->inRenderPass = true;
			_impl->passArea = RectI{0, 0, area.x, area.y};
			_impl->boundPipelineIndex = 0;
			_impl->pipelineRefused = false;
			_impl->frontFaceSet = false;
			std::fill(std::begin(_impl->boundSets[0]), std::end(_impl->boundSets[0]), BoundSet{});
			_impl->setsChecked = false;
			SetViewportScissor(_impl->passArea);
		}
	}

	void CommandList::EndRenderPass() {
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "EndRenderPass without a pass open");
		if (_impl->renderEncoder) {
			[_impl->renderEncoder endEncoding];
			_impl->renderEncoder = nil;
		}
		_impl->inRenderPass = false;
		_impl->boundPipelineIndex = 0;
		_impl->pipelineRefused = false;
		_impl->setsChecked = false;
	}

	void CommandList::SetPipeline(PipelineHandle pipeline) {
		DeviceImpl& d = *_impl->device;
		PipelineResource* resource = d.pipelines.Resolve(pipeline);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "SetPipeline: stale handle");
			return;
		}
		const bool valid = resource->isCompute ? (resource->computeState != nil) : (resource->renderState != nil);
		if (!valid) {
			if (!d.lost && !d.deadPipelineWarned) {
				d.deadPipelineWarned = true;
				SLT_LOG_WARN("Graphics", "SetPipeline: pipeline is from before device rebuild. Recreate it");
			}
			_impl->boundPipelineIndex = 0;
			_impl->pipelineRefused = true;
			_impl->setsChecked = false;
			return;
		}
		SLT_CORE_ASSERT_MSG(!resource->isCompute || !_impl->inRenderPass, "a compute pipeline bound inside a render pass");
#if defined(SLT_ENABLE_ASSERTS)
		if (_impl->inRenderPass && !resource->isCompute) {
			SLT_CORE_ASSERT_MSG(resource->colorFormatCount == _impl->passColorCount, "pipeline color attachment count differs from the pass");
			for (u32 i = 0; i < resource->colorFormatCount; ++i) {
				SLT_CORE_ASSERT_MSG(resource->colorFormats[i] == _impl->passColorFormats[i], "pipeline color format differs from the pass attachment");
			}
			SLT_CORE_ASSERT_MSG(resource->depthFormat == _impl->passDepthFormat, "pipeline depth format differs from the pass attachment");
			SLT_CORE_ASSERT_MSG(resource->samples == _impl->passSamples, "pipeline sample count differs from the pass attachments");
		}
#endif
		_impl->boundPipelineIndex = pipeline.index;
		_impl->pipelineRefused = false;
		_impl->setsChecked = false;
		if (d.lost) {
			return;
		}

		if (resource->isCompute) {
			_impl->computePipelineApplied = false;
			if (_impl->computeEncoder) {
				[_impl->computeEncoder setComputePipelineState:resource->computeState];
				if (resource->bindsTable && d.table.buffer) {
					[_impl->computeEncoder setBuffer:d.table.buffer offset:0 atIndex:TABLE_SET];
				}
				_impl->computePipelineApplied = true;
			}
			return;
		}

		if (_impl->renderEncoder) {
			[_impl->renderEncoder setRenderPipelineState:resource->renderState];
			if (resource->depthStencilState) {
				[_impl->renderEncoder setDepthStencilState:resource->depthStencilState];
			}
			[_impl->renderEncoder setCullMode:resource->cullMode];
			[_impl->renderEncoder setTriangleFillMode:resource->fillMode];
			if (resource->bindsTable && d.table.buffer) {
				[_impl->renderEncoder setVertexBuffer:d.table.buffer offset:0 atIndex:TABLE_SET];
				[_impl->renderEncoder setFragmentBuffer:d.table.buffer offset:0 atIndex:TABLE_SET];
			}
			_impl->frontFaceSet = false;
			SetFrontFace(FrontFace::Clockwise);
			if (resource->dynamicDepthBias) {
				[_impl->renderEncoder setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
			} else {
				[_impl->renderEncoder setDepthBias:resource->depthBiasConstant slopeScale:resource->depthBiasSlope clamp:0.0f];
			}
		}
	}

	void CommandList::SetFrontFace(FrontFace face) {
		DeviceImpl& d = *_impl->device;
		if (d.lost || !_impl->renderEncoder || (_impl->frontFaceSet && _impl->frontFace == face)) {
			return;
		}
		[_impl->renderEncoder setFrontFacingWinding:face == FrontFace::CounterClockwise ? MTLWindingCounterClockwise : MTLWindingClockwise];
		_impl->frontFace = face;
		_impl->frontFaceSet = true;
	}

	void CommandList::SetDepthBias(f32 constant, f32 slope) {
		DeviceImpl& d = *_impl->device;
		const bool dynamic = _impl->boundPipelineIndex != 0 && d.pipelines.slots[_impl->boundPipelineIndex].resource.dynamicDepthBias;
		SLT_CORE_ASSERT_MSG(dynamic, "SetDepthBias on pipeline without dynamicDepthBias");
		if (d.lost || !dynamic || !_impl->renderEncoder) {
			return;
		}
		[_impl->renderEncoder setDepthBias:constant slopeScale:slope clamp:0.0f];
	}

	void CommandList::SetViewportScissor(RectI rect) {
		DeviceImpl& d = *_impl->device;
		if (d.lost || !_impl->renderEncoder) {
			return;
		}
		MTLViewport vp{};
		vp.originX = static_cast<f64>(rect.position.x);
		vp.originY = static_cast<f64>(rect.position.y);
		vp.width = static_cast<f64>(std::max(0, rect.size.x));
		vp.height = static_cast<f64>(std::max(0, rect.size.y));
		vp.znear = 0.0;
		vp.zfar = 1.0;
		[_impl->renderEncoder setViewport:vp];
		SetScissor(rect);
	}

	void CommandList::SetScissor(RectI rect) {
		DeviceImpl& d = *_impl->device;
		if (_audit) {
			_audit->SetScissor(rect);
		}
		if (d.lost || !_impl->renderEncoder) {
			return;
		}
		const i32 passW = std::max(0, _impl->passArea.size.x);
		const i32 passH = std::max(0, _impl->passArea.size.y);
		const i32 x0 = std::clamp(rect.position.x, 0, passW);
		const i32 y0 = std::clamp(rect.position.y, 0, passH);
		const i32 x1 = std::clamp(rect.position.x + std::max(0, rect.size.x), x0, passW);
		const i32 y1 = std::clamp(rect.position.y + std::max(0, rect.size.y), y0, passH);
		MTLScissorRect sc{};
		sc.x = static_cast<NSUInteger>(x0);
		sc.y = static_cast<NSUInteger>(y0);
		sc.width = static_cast<NSUInteger>(x1 - x0);
		sc.height = static_cast<NSUInteger>(y1 - y0);
		[_impl->renderEncoder setScissorRect:sc];
	}

	void CommandList::ClearDepth(RectI rect, f32 depth) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass && _impl->passColorCount == 0 && _impl->passDepthFormat != Format::Unknown,
							"ClearDepth outside a depth-only pass");
		if (d.lost || !_impl->renderEncoder || rect.size.x <= 0 || rect.size.y <= 0) {
			return;
		}
		id<MTLRenderPipelineState> pipeline = d.DepthClearPipeline(_impl->passDepthFormat, _impl->passSamples);
		if (!pipeline || !d.depthClearState) {
			return;
		}
		MTLViewport vp{};
		vp.originX = static_cast<f64>(rect.position.x);
		vp.originY = static_cast<f64>(rect.position.y);
		vp.width = static_cast<f64>(rect.size.x);
		vp.height = static_cast<f64>(rect.size.y);
		vp.znear = static_cast<f64>(depth);
		vp.zfar = static_cast<f64>(depth);
		[_impl->renderEncoder setViewport:vp];
		SetScissor(rect);
		[_impl->renderEncoder setRenderPipelineState:pipeline];
		[_impl->renderEncoder setDepthStencilState:d.depthClearState];
		[_impl->renderEncoder setCullMode:MTLCullModeNone];
		[_impl->renderEncoder setTriangleFillMode:MTLTriangleFillModeFill];
		[_impl->renderEncoder setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
		[_impl->renderEncoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
		_impl->boundPipelineIndex = 0;
		_impl->setsChecked = false;
	}

	void CommandList::BindTransientSet(u32 setIndex, TransientSet set) {
		DeviceImpl& d = *_impl->device;
		if (d.lost || _impl->pipelineRefused) {
			return;
		}
		if (_impl->boundPipelineIndex == 0 || setIndex >= TABLE_SET) {
			SLT_LOG_WARN("Graphics", "BindTransientSet: invalid set or no pipeline bound");
			return;
		}
		PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		if (pipeline.bindings.OfSet(setIndex).empty()) {
			return;
		}
		if (!set.IsValid()) {
			const u32 point = pipeline.isCompute ? 1u : 0u;
			_impl->boundSets[point][setIndex].bound = false;
			if (pipeline.isCompute) {
				_impl->computeSets[setIndex] = TransientSet{};
			}
			_impl->setsChecked = false;
			return;
		}
		if (pipeline.isCompute) {
			_impl->computeSets[setIndex] = set;
			if (_impl->computeEncoder) {
				BindTransientSetToCompute(d, *_impl, setIndex, set);
			}
			NoteBoundSet(*_impl, pipeline, setIndex);
			return;
		}
		if (_impl->renderEncoder) {
			BindTransientSetToRender(d, *_impl, setIndex, set);
		}
		NoteBoundSet(*_impl, pipeline, setIndex);
	}

	void CommandList::PushConstants(std::span<const u8> data) {
		DeviceImpl& d = *_impl->device;
		if (d.lost || _impl->pipelineRefused) {
			return;
		}
		if (_impl->boundPipelineIndex == 0) {
			SLT_LOG_WARN("Graphics", "PushConstants: no pipeline bound");
			return;
		}
		PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		SLT_CORE_ASSERT_MSG(data.size() <= pipeline.pushConstantSize, "push constant data exceeds the pipeline's declared size");
		if (data.empty()) {
			return;
		}
		// pad inline push blocks to 16 bytes so Metal struct tail alignment matches validation
		alignas(16) u8 padded[256];
		const void* bytes = data.data();
		size_t byteLen = data.size();
		if (byteLen <= sizeof(padded) && (byteLen & 15u) != 0) {
			const size_t alignedLen = std::min<size_t>((byteLen + 15u) & ~size_t(15u), sizeof(padded));
			std::memcpy(padded, bytes, byteLen);
			std::memset(padded + byteLen, 0, alignedLen - byteLen);
			bytes = padded;
			byteLen = alignedLen;
		}
		if (pipeline.isCompute) {
			const u32 copyLen = static_cast<u32>(std::min<size_t>(byteLen, sizeof(_impl->computePushData)));
			std::memcpy(_impl->computePushData, bytes, copyLen);
			_impl->computePushSize = copyLen;
			if (_impl->computeEncoder) {
				[_impl->computeEncoder setBytes:bytes length:byteLen atIndex:PUSH_CONSTANT_BUFFER_INDEX];
			}
			return;
		}
		if (_impl->renderEncoder) {
			[_impl->renderEncoder setVertexBytes:bytes length:byteLen atIndex:PUSH_CONSTANT_BUFFER_INDEX];
			[_impl->renderEncoder setFragmentBytes:bytes length:byteLen atIndex:PUSH_CONSTANT_BUFFER_INDEX];
		}
	}

	void CommandList::BindIndexBuffer(BufferHandle buffer, bool sixteenBit) {
		DeviceImpl& d = *_impl->device;
		BufferResource* resource = d.buffers.Resolve(buffer);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "BindIndexBuffer: stale handle");
			return;
		}
		if (d.lost) {
			return;
		}
		_impl->indexBuffer = resource->buffer;
		_impl->indexType = sixteenBit ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
		_impl->indexStride = sixteenBit ? 2u : 4u;
	}

	void CommandList::Draw(u32 vertexCount, u32 instanceCount) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "Draw outside a render pass");
		if (d.lost || _impl->pipelineRefused || !_impl->renderEncoder || _impl->boundPipelineIndex == 0 || vertexCount == 0 || instanceCount == 0) {
			return;
		}
		if (!HasSets(d, *_impl)) {
			return;
		}
		const PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		[_impl->renderEncoder drawPrimitives:pipeline.primitiveType
								 vertexStart:0
								 vertexCount:vertexCount
							   instanceCount:instanceCount];
	}

	void CommandList::DrawIndexed(u32 indexCount, u32 firstIndex, u32 instanceCount) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "DrawIndexed outside a render pass");
		if (d.lost || _impl->pipelineRefused || !_impl->renderEncoder || !_impl->indexBuffer || _impl->boundPipelineIndex == 0 ||
			indexCount == 0 || instanceCount == 0) {
			return;
		}
		if (!HasSets(d, *_impl)) {
			return;
		}
		const PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		[_impl->renderEncoder drawIndexedPrimitives:pipeline.primitiveType
										 indexCount:indexCount
										  indexType:_impl->indexType
										indexBuffer:_impl->indexBuffer
								  indexBufferOffset:static_cast<NSUInteger>(firstIndex) * _impl->indexStride
									  instanceCount:instanceCount];
	}

	void CommandList::DrawIndirect(BufferHandle arguments, u64 offset) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "DrawIndirect outside a render pass");
		if (d.lost || _impl->pipelineRefused || !_impl->renderEncoder || _impl->boundPipelineIndex == 0) {
			return;
		}
		BufferResource* resource = d.buffers.Resolve(arguments);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "DrawIndirect: stale handle");
			return;
		}
		SLT_CORE_ASSERT_MSG(HasFlag(resource->usage, BufferUsage::Indirect), "indirect arguments in a buffer created without Indirect usage");
		SLT_CORE_ASSERT_MSG(resource->state == ResourceState::IndirectArgument, "indirect arguments must be in the IndirectArgument state");
		SLT_CORE_ASSERT_MSG(offset % 4 == 0 && offset + 16 <= resource->size, "indirect arguments run past the buffer or are misaligned");
		if (!HasSets(d, *_impl)) {
			return;
		}
		const PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		[_impl->renderEncoder drawPrimitives:pipeline.primitiveType
							  indirectBuffer:resource->buffer
						indirectBufferOffset:static_cast<NSUInteger>(offset)];
	}

	void CommandList::Dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "a dispatch inside a render pass");
		if (d.lost || _impl->pipelineRefused) {
			return;
		}
		if (!BoundForCompute(d, *_impl)) {
			SLT_LOG_WARN("Graphics", "Dispatch: no compute pipeline bound");
			return;
		}
		if (groupsX == 0 || groupsY == 0 || groupsZ == 0) {
			return;
		}
		if (!HasSets(d, *_impl)) {
			return;
		}
		id<MTLComputeCommandEncoder> encoder = EnsureComputeEncoder(*_impl);
		if (!encoder) {
			return;
		}
		const PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		[encoder dispatchThreadgroups:MTLSizeMake(groupsX, groupsY, groupsZ)
				threadsPerThreadgroup:pipeline.threadsPerThreadgroup];
	}

	void CommandList::DispatchIndirect(BufferHandle arguments, u64 offset) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "a dispatch inside a render pass");
		BufferResource* resource = d.buffers.Resolve(arguments);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "DispatchIndirect: stale handle");
			return;
		}
		if (d.lost || _impl->pipelineRefused) {
			return;
		}
		if (!BoundForCompute(d, *_impl)) {
			SLT_LOG_WARN("Graphics", "DispatchIndirect: no compute pipeline bound");
			return;
		}
		SLT_CORE_ASSERT_MSG(HasFlag(resource->usage, BufferUsage::Indirect), "indirect arguments in a buffer created without Indirect usage");
		SLT_CORE_ASSERT_MSG(resource->state == ResourceState::IndirectArgument, "indirect arguments must be in the IndirectArgument state");
		SLT_CORE_ASSERT_MSG(offset % 4 == 0 && offset + 12 <= resource->size, "indirect arguments run past the buffer or are misaligned");
		if (!HasSets(d, *_impl)) {
			return;
		}
		id<MTLComputeCommandEncoder> encoder = EnsureComputeEncoder(*_impl);
		if (!encoder) {
			return;
		}
		const PipelineResource& pipeline = d.pipelines.slots[_impl->boundPipelineIndex].resource;
		[encoder dispatchThreadgroupsWithIndirectBuffer:resource->buffer
								   indirectBufferOffset:static_cast<NSUInteger>(offset)
								  threadsPerThreadgroup:pipeline.threadsPerThreadgroup];
	}

	void CommandList::CopyBufferRegion(BufferHandle src, BufferHandle dst, u64 srcOffset, u64 dstOffset, u64 size) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "copies are illegal inside a render pass");
		BufferResource* srcResource = d.buffers.Resolve(src);
		BufferResource* dstResource = d.buffers.Resolve(dst);
		if (!srcResource || !dstResource) {
			SLT_LOG_WARN("Graphics", "CopyBufferRegion: stale handle");
			return;
		}
		++dstResource->contentVersion;
		if (d.lost || size == 0) {
			return;
		}
		id<MTLBlitCommandEncoder> blit = EnsureBlitEncoder(*_impl);
		if (blit) {
			[blit copyFromBuffer:srcResource->buffer
					 sourceOffset:static_cast<NSUInteger>(srcOffset)
						 toBuffer:dstResource->buffer
				destinationOffset:static_cast<NSUInteger>(dstOffset)
							 size:static_cast<NSUInteger>(size)];
		}
	}

	void CommandList::CopyBufferToTexture(BufferHandle src, TextureHandle dst, u32 mipLevel) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "copies are illegal inside a render pass");
		BufferResource* srcResource = d.buffers.Resolve(src);
		TextureResource* dstResource = d.textures.Resolve(dst);
		if (!srcResource || !dstResource) {
			SLT_LOG_WARN("Graphics", "CopyBufferToTexture: stale handle");
			return;
		}
		++dstResource->contentVersion;
		SLT_CORE_ASSERT_MSG(dstResource->state == ResourceState::TransferDst, "destination must be in TransferDst state");
		if (d.lost) {
			return;
		}
		id<MTLBlitCommandEncoder> blit = EnsureBlitEncoder(*_impl);
		if (!blit) {
			return;
		}
		const u32 mipWidth = static_cast<u32>(std::max(1, dstResource->size.x >> mipLevel));
		const u32 mipHeight = static_cast<u32>(std::max(1, dstResource->size.y >> mipLevel));
		const u32 bytesPerRow = FormatBytesPerRow(dstResource->format, mipWidth);
		const u32 bytesPerImage = static_cast<u32>(FormatLevelBytes(dstResource->format, {static_cast<i32>(mipWidth), static_cast<i32>(mipHeight)}));
		[blit copyFromBuffer:srcResource->buffer
				   sourceOffset:0
			  sourceBytesPerRow:bytesPerRow
			sourceBytesPerImage:bytesPerImage
					 sourceSize:MTLSizeMake(mipWidth, mipHeight, 1)
					  toTexture:dstResource->texture
			   destinationSlice:0
			   destinationLevel:mipLevel
			  destinationOrigin:MTLOriginMake(0, 0, 0)];
	}

	void CommandList::CopyTextureToBuffer(TextureHandle src, BufferHandle dst, u64 dstOffset, u32 mipLevel, u32 layer) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "copies are illegal inside a render pass");
		TextureResource* srcResource = d.textures.Resolve(src);
		BufferResource* dstResource = d.buffers.Resolve(dst);
		if (!srcResource || !dstResource) {
			SLT_LOG_WARN("Graphics", "CopyTextureToBuffer: stale handle");
			return;
		}
		++dstResource->contentVersion;
		SLT_CORE_ASSERT_MSG(srcResource->state == ResourceState::TransferSrc, "source must be in TransferSrc state");
		if (d.lost) {
			return;
		}
		if (mipLevel >= srcResource->mipLevels || layer >= srcResource->arrayLayers) {
			SLT_LOG_ERROR("Graphics", "CopyTextureToBuffer: mip {} layer {} out of range ({} mip(s), {} layer(s))", mipLevel, layer,
						  srcResource->mipLevels, srcResource->arrayLayers);
			return;
		}
		id<MTLBlitCommandEncoder> blit = EnsureBlitEncoder(*_impl);
		if (!blit) {
			return;
		}
		const u32 mipWidth = static_cast<u32>(std::max(1, srcResource->size.x >> mipLevel));
		const u32 mipHeight = static_cast<u32>(std::max(1, srcResource->size.y >> mipLevel));
		const u32 bytesPerRow = FormatBytesPerRow(srcResource->format, mipWidth);
		const u32 bytesPerImage = static_cast<u32>(FormatLevelBytes(srcResource->format, {static_cast<i32>(mipWidth), static_cast<i32>(mipHeight)}));
		[blit copyFromTexture:srcResource->texture
						 sourceSlice:layer
						 sourceLevel:mipLevel
						sourceOrigin:MTLOriginMake(0, 0, 0)
						  sourceSize:MTLSizeMake(mipWidth, mipHeight, 1)
							toBuffer:dstResource->buffer
				   destinationOffset:static_cast<NSUInteger>(dstOffset)
			  destinationBytesPerRow:bytesPerRow
			destinationBytesPerImage:bytesPerImage];
	}

	void CommandList::GenerateMips(TextureHandle target) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "a mip chain is illegal inside a render pass");
		TextureResource* resource = d.textures.Resolve(target);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "GenerateMips: stale handle");
			return;
		}
		SLT_CORE_ASSERT_MSG(!IsDepthFormat(resource->format), "GenerateMips on a depth texture");
		if (!d.lost && resource->mipLevels > 1) {
			id<MTLBlitCommandEncoder> blit = EnsureBlitEncoder(*_impl);
			if (blit) {
				[blit generateMipmapsForTexture:resource->texture];
			}
		}
		resource->state = ResourceState::ShaderResource;
		++resource->contentVersion;
	}

	void CommandList::ResolveTexture(TextureHandle src, TextureHandle dst) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "a resolve is illegal inside a render pass");
		if (_audit) {
			_audit->Resolve(src, dst);
		}
		TextureResource* srcResource = d.textures.Resolve(src);
		TextureResource* dstResource = d.textures.Resolve(dst);
		if (!srcResource || !dstResource) {
			SLT_LOG_WARN("Graphics", "ResolveTexture: stale handle");
			return;
		}
		if (srcResource->samples <= 1 || dstResource->samples != 1 ||
			srcResource->format != dstResource->format || srcResource->size != dstResource->size) {
			SLT_LOG_ERROR("Graphics", "ResolveTexture: {}x -> {}x, formats {}/{} (needs a multisample source and a matching single-sample destination)",
						  srcResource->samples, dstResource->samples,
						  static_cast<u32>(srcResource->format), static_cast<u32>(dstResource->format));
			return;
		}
		SLT_CORE_ASSERT_MSG(srcResource->state == ResourceState::TransferSrc, "resolve source must be in TransferSrc state");
		SLT_CORE_ASSERT_MSG(dstResource->state == ResourceState::TransferDst, "resolve destination must be in TransferDst state");
		++dstResource->contentVersion;
		if (d.lost || !_impl->commandBuffer) {
			return;
		}

		@autoreleasepool {
			EndActiveNonRenderEncoder(*_impl);
			MTLRenderPassDescriptor* passDesc = [MTLRenderPassDescriptor renderPassDescriptor];
			passDesc.colorAttachments[0].texture = srcResource->texture;
			passDesc.colorAttachments[0].loadAction = srcResource->memoryless ? MTLLoadActionDontCare : MTLLoadActionLoad;
			passDesc.colorAttachments[0].resolveTexture = dstResource->texture;
			passDesc.colorAttachments[0].storeAction = srcResource->memoryless ? MTLStoreActionMultisampleResolve
																			   : MTLStoreActionStoreAndMultisampleResolve;
			id<MTLRenderCommandEncoder> enc = [_impl->commandBuffer renderCommandEncoderWithDescriptor:passDesc];
			[enc endEncoding];
		}
	}

	void CommandList::Breadcrumb(const char* name) {
		if (_audit) {
			_audit->Breadcrumb(name);
		}
		if (!name || !*name || (!_impl->renderEncoder && !_impl->computeEncoder && !_impl->blitEncoder)) {
			return;
		}
		NSString* label = [NSString stringWithUTF8String:name];
		if (_impl->renderEncoder) {
			[_impl->renderEncoder insertDebugSignpost:label];
		} else if (_impl->computeEncoder) {
			[_impl->computeEncoder insertDebugSignpost:label];
		} else if (_impl->blitEncoder) {
			[_impl->blitEncoder insertDebugSignpost:label];
		}
	}

} // namespace Shalltear::RHI
