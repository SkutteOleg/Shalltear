#include "Graphics/CommandAudit.h"
#include "Graphics/WebGPU/WebGPUInternal.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	namespace {

		CommandAudit* _audit = nullptr;

		void ResetApplied(CommandListImpl& list) {
			list.appliedRender = nullptr;
			list.appliedCompute = nullptr;
			for (u32 group = 0; group < MAX_DESCRIPTOR_SETS; ++group) {
				list.appliedGroups[group] = nullptr;
				list.appliedOffsetCounts[group] = 0;
			}
			list.indexApplied = false;
		}

		bool SameOffsets(const CommandListImpl& list, u32 group, const u32* offsets, u32 count) {
			return list.appliedOffsetCounts[group] == count && std::equal(offsets, offsets + count, list.appliedOffsets[group]);
		}

		void RememberGroup(CommandListImpl& list, u32 group, WGPUBindGroup bound, const u32* offsets, u32 count) {
			list.appliedGroups[group] = bound;
			list.appliedOffsetCounts[group] = count;
			std::copy(offsets, offsets + count, list.appliedOffsets[group]);
		}

		void WarnSkipped(PipelineResource& pipeline, u32 set) {
			if (!pipeline.skipWarned) {
				pipeline.skipWarned = true;
				SLT_LOG_WARN("Graphics", "work with '{}' skipped (set {} isn't bound)", pipeline.debugName, set);
			}
		}

		struct GroupChoice {
			WGPUBindGroup group = nullptr;
			const u32* offsets = nullptr;
			u32 count = 0;
		};

		bool ChooseGroup(DeviceImpl& d, CommandListImpl& list, PipelineResource& pipeline, u32 group, GroupChoice& out) {
			if (pipeline.groupLayouts[group] == NO_LAYOUT) {
				out = {d.emptyGroup, nullptr, 0};
				return true;
			}
			FrameContext& frame = d.frames[d.frameIndex];
			const u32 bound = list.sets[group];
			if (bound == 0 || bound > frame.records.size()) {
				return false;
			}
			TransientRecord& record = frame.records[bound - 1];
			if (record.layoutIndex != pipeline.groupLayouts[group] || !d.RefreshRecord(frame, record, pipeline.debugName)) {
				return false;
			}
			out = {record.group, record.dynamicOffsets, record.dynamicCount};
			return true;
		}

		bool ApplyGroups(DeviceImpl& d, CommandListImpl& list, PipelineResource& pipeline, bool render) {
			for (u32 group = 0; group < pipeline.groupCount; ++group) {
				GroupChoice choice;
				u32 set3Offsets[2] = {};
				if (group == TABLE_SET) {
					if (pipeline.pushBlock && list.push.page == NO_SLOT) {
						if (d.zeroPush.page == NO_SLOT) {
							u8* cpu = nullptr;
							d.zeroPush = d.AllocateSlot(cpu);
						}
						list.push = d.zeroPush;
					}
					SlotRef bases = list.bases;
					if (pipeline.basesBlock && bases.page == NO_SLOT) {
						if (d.zeroPush.page == NO_SLOT) {
							u8* cpu = nullptr;
							d.zeroPush = d.AllocateSlot(cpu);
						}
						bases = d.zeroPush;
					}
					choice.group = d.Set3Group(pipeline, list.push, bases);
					if (pipeline.pushBlock) {
						set3Offsets[choice.count++] = list.push.offset;
					}
					if (pipeline.basesBlock) {
						set3Offsets[choice.count++] = bases.offset;
					}
					choice.offsets = set3Offsets;
					if (!choice.group) {
						WarnSkipped(pipeline, group);
						return false;
					}
				} else if (!ChooseGroup(d, list, pipeline, group, choice)) {
					WarnSkipped(pipeline, group);
					return false;
				}
				if (choice.group == list.appliedGroups[group] && SameOffsets(list, group, choice.offsets, choice.count)) {
					continue;
				}
				if (render) {
					wgpuRenderPassEncoderSetBindGroup(list.renderPass, group, choice.group, choice.count, choice.offsets);
				} else {
					wgpuComputePassEncoderSetBindGroup(list.computePass, group, choice.group, choice.count, choice.offsets);
				}
				RememberGroup(list, group, choice.group, choice.offsets, choice.count);
			}
			return true;
		}

		bool ApplyRender(DeviceImpl& d, CommandListImpl& list) {
			if (!list.renderPass || list.boundPipelineIndex == 0) {
				return false;
			}
			PipelineResource& pipeline = d.pipelines.slots[list.boundPipelineIndex].resource;
			if (pipeline.compute) {
				return false;
			}
			WGPURenderPipeline variant = d.RenderVariant(pipeline, list.frontFace, list.biasConstant, list.biasSlope);
			if (!variant) {
				return false;
			}
			if (variant != list.appliedRender) {
				wgpuRenderPassEncoderSetPipeline(list.renderPass, variant);
				list.appliedRender = variant;
			}
			return ApplyGroups(d, list, pipeline, true);
		}

		bool ComposeBases(DeviceImpl& d, CommandListImpl& list, PipelineResource& pipeline) {
			u32 words[BASES_WORDS] = {};
			FrameContext& frame = d.frames[d.frameIndex];
			for (u32 set = 0; set < BASES_SETS; ++set) {
				std::span<const HeapBase> bases;
				if (const u32 bound = list.sets[set]; bound != 0 && bound <= frame.records.size()) {
					const TransientRecord& record = frame.records[bound - 1];
					bases = {frame.bases.data() + record.firstBase, record.baseCount};
				}
				for (const PipelineBinding& binding : pipeline.bindings.OfSet(set)) {
					if (binding.type != DescriptorType::StorageBuffer) {
						continue;
					}
					const u32 word = set * BASES_PER_SET + binding.binding;
					const auto base = std::find_if(bases.begin(), bases.end(), [word](const HeapBase& candidate) { return candidate.word == word; });
					// base 0 = another buffer's memory (holy shit)
					if (base == bases.end()) {
						WarnSkipped(pipeline, set);
						return false;
					}
					words[word] = base->offset;
				}
			}
			if (list.basesValid && std::memcmp(words, list.basesWords, sizeof(words)) == 0) {
				return true;
			}
			u8* cpu = nullptr;
			const SlotRef slot = d.AllocateSlot(cpu);
			if (!cpu) {
				return false;
			}
			std::memcpy(cpu, words, sizeof(words));
			std::memcpy(list.basesWords, words, sizeof(words));
			list.bases = slot;
			list.basesValid = true;
			return true;
		}

		bool EnsureComputePass(CommandListImpl& list) {
			if (!list.encoder) {
				return false;
			}
			if (!list.computePass) {
				WGPUComputePassDescriptor desc = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
				list.computePass = wgpuCommandEncoderBeginComputePass(list.encoder, &desc);
				ResetApplied(list);
			}
			return list.computePass != nullptr;
		}

		bool ApplyCompute(DeviceImpl& d, CommandListImpl& list) {
			PipelineResource& pipeline = d.pipelines.slots[list.boundPipelineIndex].resource;
			if (!pipeline.computePipeline || !EnsureComputePass(list)) {
				return false;
			}
			if (pipeline.computePipeline != list.appliedCompute) {
				wgpuComputePassEncoderSetPipeline(list.computePass, pipeline.computePipeline);
				list.appliedCompute = pipeline.computePipeline;
			}
			if (pipeline.basesBlock && !ComposeBases(d, list, pipeline)) {
				return false;
			}
			return ApplyGroups(d, list, pipeline, false);
		}

		bool BoundForCompute(const DeviceImpl& d, const CommandListImpl& list) {
			return list.boundPipelineIndex != 0 && d.pipelines.slots[list.boundPipelineIndex].resource.compute;
		}

		void CopyRows(CommandListImpl& list, WGPUTexelCopyBufferInfo buffer, WGPUTexelCopyTextureInfo texture, u32 width, u32 rows, u32 rowBytes,
					  u32 blockSize, bool toTexture) {
			auto copy = [&](const WGPUExtent3D& extent) {
				if (toTexture) {
					wgpuCommandEncoderCopyBufferToTexture(list.encoder, &buffer, &texture, &extent);
				} else {
					wgpuCommandEncoderCopyTextureToBuffer(list.encoder, &texture, &buffer, &extent);
				}
			};
			if (rowBytes % 256 == 0) {
				buffer.layout.bytesPerRow = rowBytes;
				buffer.layout.rowsPerImage = rows;
				copy({width, rows * blockSize, 1});
				return;
			}
			const u64 start = buffer.layout.offset;
			const u32 originY = texture.origin.y;
			buffer.layout.bytesPerRow = WGPU_COPY_STRIDE_UNDEFINED;
			buffer.layout.rowsPerImage = WGPU_COPY_STRIDE_UNDEFINED;
			for (u32 row = 0; row < rows; ++row) {
				buffer.layout.offset = start + static_cast<u64>(row) * rowBytes;
				texture.origin.y = originY + row * blockSize;
				copy({width, blockSize, 1});
			}
		}

	} // anonymous namespace

	void SetCommandAudit(CommandAudit* audit) {
		_audit = audit;
	}

	void DeviceImpl::EndComputePass(CommandListImpl& list) {
		if (list.computePass) {
			wgpuComputePassEncoderEnd(list.computePass);
			wgpuComputePassEncoderRelease(list.computePass);
			list.computePass = nullptr;
			ResetApplied(list);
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
		resource->state = newState;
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
	}

	void CommandList::BeginRenderPass(const RenderPassDesc& desc) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(!_impl->inRenderPass, "BeginRenderPass while a pass is open");
		if (_audit) {
			_audit->BeginRenderPass(desc);
		}
		d.EndComputePass(*_impl);

		WGPURenderPassColorAttachment colors[MAX_COLOR_ATTACHMENTS] = {};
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
			SLT_CORE_ASSERT_MSG(attachment.mip < resource->mipLevels, "color attachment mip has no view (out of range)");
			_impl->passColorFormats[_impl->passColorCount++] = resource->format;
			_impl->passSamples = resource->samples;
			++resource->contentVersion;
			WGPURenderPassColorAttachment& color = colors[colorCount++];
			color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
			color.view = d.LevelView(*resource, attachment.mip, attachment.layer);
			color.loadOp = attachment.load == LoadOp::Load ? WGPULoadOp_Load : WGPULoadOp_Clear;
			color.storeOp = attachment.store == StoreOp::Store ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
			color.clearValue = {attachment.clearColor.r, attachment.clearColor.g, attachment.clearColor.b, attachment.clearColor.a};
			area = Vec2I{std::max(resource->size.x >> attachment.mip, 1), std::max(resource->size.y >> attachment.mip, 1)};
			if (!attachment.resolve.IsValid()) {
				continue;
			}
			TextureResource* target = d.textures.Resolve(attachment.resolve);
			if (!target) {
				SLT_LOG_ERROR("Graphics", "BeginRenderPass: stale resolve attachment");
				return;
			}
			if (resource->samples <= 1 || target->samples != 1 || target->format != resource->format || target->size != area ||
				!HasFlag(target->usage, TextureUsage::RenderTarget) || resource->format == Format::R32Uint) {
				SLT_LOG_ERROR("Graphics", "BeginRenderPass: resolve {}x -> {}x, formats {}/{} (needs a multisample attachment and a "
										  "single-sample render target of its format and size)",
							  resource->samples, target->samples, static_cast<u32>(resource->format), static_cast<u32>(target->format));
				return;
			}
			SLT_CORE_ASSERT_MSG(target->state == ResourceState::RenderTarget, "resolve attachment must be in RenderTarget state");
			color.resolveTarget = d.LevelView(*target, 0, 0);
			++target->contentVersion;
		}

		WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
		bool hasDepth = false;
		if (desc.depth) {
			TextureResource* resource = d.textures.Resolve(desc.depth->texture);
			if (!resource) {
				SLT_LOG_ERROR("Graphics", "BeginRenderPass: stale depth attachment");
				return;
			}
			SLT_CORE_ASSERT_MSG(resource->state == ResourceState::DepthWrite, "depth attachment must be in DepthWrite state");
			SLT_CORE_ASSERT_MSG(desc.depth->layer < resource->arrayLayers, "depth attachment layer is out of range");
			depth.view = d.LevelView(*resource, 0, desc.depth->layer);
			depth.depthLoadOp = desc.depth->load == LoadOp::Load ? WGPULoadOp_Load : WGPULoadOp_Clear;
			depth.depthStoreOp = desc.depth->store == StoreOp::Store ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
			depth.depthClearValue = desc.depth->clearDepth;
			_impl->passDepthFormat = resource->format;
			++resource->contentVersion;
			hasDepth = true;
			if (colorCount == 0) {
				_impl->passSamples = resource->samples;
				area = resource->size;
			}
		}

		_impl->inRenderPass = true;
		_impl->passArea = RectI{0, 0, area.x, area.y};
		if (d.lost || !_impl->encoder) {
			return;
		}
		WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
		pass.colorAttachmentCount = colorCount;
		pass.colorAttachments = colors;
		pass.depthStencilAttachment = hasDepth ? &depth : nullptr;
		_impl->renderPass = wgpuCommandEncoderBeginRenderPass(_impl->encoder, &pass);
		ResetApplied(*_impl);
		SetViewportScissor(_impl->passArea);
	}

	void CommandList::EndRenderPass() {
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "EndRenderPass without a pass open");
		if (_impl->renderPass) {
			wgpuRenderPassEncoderEnd(_impl->renderPass);
			wgpuRenderPassEncoderRelease(_impl->renderPass);
			_impl->renderPass = nullptr;
		}
		_impl->inRenderPass = false;
		ResetApplied(*_impl);
	}

	void CommandList::SetPipeline(PipelineHandle pipeline) {
		DeviceImpl& d = *_impl->device;
		PipelineResource* resource = d.pipelines.Resolve(pipeline);
		if (!resource) {
			SLT_LOG_WARN("Graphics", "SetPipeline: stale handle");
			return;
		}
		if (!resource->IsLive()) {
			if (!d.lost && !d.deadPipelineWarned) {
				d.deadPipelineWarned = true;
				SLT_LOG_WARN("Graphics", "SetPipeline: pipeline is from before device rebuild. Recreate it");
			}
			_impl->boundPipelineIndex = 0;
			_impl->pipelineRefused = true;
			return;
		}
		SLT_CORE_ASSERT_MSG(!resource->compute || !_impl->inRenderPass, "a compute pipeline bound inside a render pass");
#if defined(SLT_ENABLE_ASSERTS)
		if (_impl->inRenderPass && !resource->compute) {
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
		if (!resource->compute) {
			_impl->frontFace = FrontFace::Clockwise;
			_impl->biasConstant = resource->depthBiasConstant;
			_impl->biasSlope = resource->depthBiasSlope;
		}
	}

	void CommandList::SetFrontFace(FrontFace face) {
		_impl->frontFace = face;
	}

	void CommandList::SetDepthBias(f32 constant, f32 slope) {
		DeviceImpl& d = *_impl->device;
		const bool dynamic = _impl->boundPipelineIndex != 0 && d.pipelines.slots[_impl->boundPipelineIndex].resource.dynamicDepthBias;
		SLT_CORE_ASSERT_MSG(dynamic, "SetDepthBias on pipeline without dynamicDepthBias");
		if (!dynamic) {
			return;
		}
		_impl->biasConstant = constant;
		_impl->biasSlope = slope;
	}

	void CommandList::SetViewportScissor(RectI rect) {
		if (!_impl->renderPass) {
			return;
		}
		wgpuRenderPassEncoderSetViewport(_impl->renderPass, static_cast<f32>(rect.position.x), static_cast<f32>(rect.position.y),
										 static_cast<f32>(std::max(0, rect.size.x)), static_cast<f32>(std::max(0, rect.size.y)), 0.0f, 1.0f);
		SetScissor(rect);
	}

	void CommandList::SetScissor(RectI rect) {
		if (_audit) {
			_audit->SetScissor(rect);
		}
		if (!_impl->renderPass) {
			return;
		}
		const RectI& area = _impl->passArea;
		const i32 left = std::clamp(rect.position.x, 0, area.size.x);
		const i32 top = std::clamp(rect.position.y, 0, area.size.y);
		const i32 right = std::clamp(rect.position.x + std::max(0, rect.size.x), left, area.size.x);
		const i32 bottom = std::clamp(rect.position.y + std::max(0, rect.size.y), top, area.size.y);
		wgpuRenderPassEncoderSetScissorRect(_impl->renderPass, static_cast<u32>(left), static_cast<u32>(top), static_cast<u32>(right - left),
											static_cast<u32>(bottom - top));
	}

	void CommandList::ClearDepth(RectI rect, f32 depth) {
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass && _impl->passColorCount == 0 && _impl->passDepthFormat != Format::Unknown,
							"ClearDepth outside a depth-only pass");
		if (!_impl->renderPass || rect.size.x <= 0 || rect.size.y <= 0) {
			return;
		}
		WGPURenderPipeline pipeline = _impl->device->DepthClearPipeline(_impl->passSamples);
		if (!pipeline) {
			return;
		}
		wgpuRenderPassEncoderSetViewport(_impl->renderPass, static_cast<f32>(rect.position.x), static_cast<f32>(rect.position.y),
										 static_cast<f32>(rect.size.x), static_cast<f32>(rect.size.y), depth, depth);
		SetScissor(rect);
		wgpuRenderPassEncoderSetPipeline(_impl->renderPass, pipeline);
		wgpuRenderPassEncoderDraw(_impl->renderPass, 3, 1, 0, 0);
		ResetApplied(*_impl);
	}

	void CommandList::BindTransientSet(u32 setIndex, TransientSet set) {
		DeviceImpl& d = *_impl->device;
		if (d.lost || _impl->pipelineRefused) {
			return;
		}
		if (_impl->boundPipelineIndex == 0 || setIndex >= MAX_DESCRIPTOR_SETS || set.opaque > d.frames[d.frameIndex].records.size()) {
			SLT_LOG_WARN("Graphics", "BindTransientSet: invalid set or no pipeline bound");
			return;
		}
		_impl->sets[setIndex] = static_cast<u32>(set.opaque);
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
		SLT_CORE_ASSERT_MSG(data.size() <= d.pipelines.slots[_impl->boundPipelineIndex].resource.pushConstantSize,
							"push constant data exceeds the pipeline's declared size");
		u8* cpu = nullptr;
		const SlotRef slot = d.AllocateSlot(cpu);
		if (!cpu) {
			return;
		}
		std::memcpy(cpu, data.data(), std::min<size_t>(data.size(), SLOT_SIZE));
		_impl->push = slot;
	}

	void CommandList::BindIndexBuffer(BufferHandle buffer, bool sixteenBit) {
		DeviceImpl& d = *_impl->device;
		if (!d.buffers.Resolve(buffer)) {
			SLT_LOG_WARN("Graphics", "BindIndexBuffer: stale handle");
			return;
		}
		_impl->indexBuffer = buffer;
		_impl->sixteenBit = sixteenBit;
		_impl->indexApplied = false;
	}

	void CommandList::Draw(u32 vertexCount, u32 instanceCount) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "Draw outside a render pass");
		if (d.lost || _impl->pipelineRefused || !ApplyRender(d, *_impl)) {
			return;
		}
		wgpuRenderPassEncoderDraw(_impl->renderPass, vertexCount, instanceCount, 0, 0);
	}

	void CommandList::DrawIndexed(u32 indexCount, u32 firstIndex, u32 instanceCount) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "DrawIndexed outside a render pass");
		if (d.lost || _impl->pipelineRefused || !ApplyRender(d, *_impl)) {
			return;
		}
		if (!_impl->indexApplied) {
			BufferResource* resource = d.buffers.Resolve(_impl->indexBuffer);
			u64 base = 0;
			WGPUBuffer buffer = resource ? d.GPUBufferOf(*resource, base) : nullptr;
			if (!buffer) {
				SLT_LOG_WARN("Graphics", "DrawIndexed: no index buffer bound");
				return;
			}
			wgpuRenderPassEncoderSetIndexBuffer(_impl->renderPass, buffer, _impl->sixteenBit ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32, base,
												AlignUp(resource->size, 4));
			_impl->indexApplied = true;
		}
		wgpuRenderPassEncoderDrawIndexed(_impl->renderPass, indexCount, instanceCount, firstIndex, 0, 0);
	}

	void CommandList::DrawIndirect(BufferHandle arguments, u64 offset) {
		DeviceImpl& d = *_impl->device;
		SLT_CORE_ASSERT_MSG(_impl->inRenderPass, "DrawIndirect outside a render pass");
		if (d.lost || _impl->pipelineRefused) {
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
		u64 base = 0;
		WGPUBuffer buffer = d.GPUBufferOf(*resource, base);
		if (!buffer || !ApplyRender(d, *_impl)) {
			return;
		}
		wgpuRenderPassEncoderDrawIndirect(_impl->renderPass, buffer, base + offset);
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
		if (!ApplyCompute(d, *_impl)) {
			return;
		}
		wgpuComputePassEncoderDispatchWorkgroups(_impl->computePass, groupsX, groupsY, groupsZ);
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
		u64 base = 0;
		WGPUBuffer source = d.GPUBufferOf(*resource, base);
		u64 slot = 0;
		if (!source || !_impl->encoder || !d.EnsureIndirectSpace(slot)) {
			return;
		}
		d.EndComputePass(*_impl);
		wgpuCommandEncoderCopyBufferToBuffer(_impl->encoder, source, base + offset, d.indirectArguments, slot, 12);
		if (!ApplyCompute(d, *_impl)) {
			return;
		}
		wgpuComputePassEncoderDispatchWorkgroupsIndirect(_impl->computePass, d.indirectArguments, slot);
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
		if (d.lost || !_impl->encoder || size == 0) {
			return;
		}
		if (srcOffset % 4 != 0 || dstOffset % 4 != 0 || size % 4 != 0) {
			SLT_LOG_ERROR("Graphics", "CopyBufferRegion: {} bytes from {} to {} aren't whole 4-byte words (WebGPU copies words)", size, srcOffset, dstOffset);
			return;
		}
		++dstResource->contentVersion;
		u64 srcBase = 0;
		WGPUBuffer source = d.GPUBufferOf(*srcResource, srcBase);
		if (!source) {
			SLT_LOG_ERROR("Graphics", "CopyBufferRegion: the source has no GPU copy");
			return;
		}
		d.EndComputePass(*_impl);
		FrameContext& frame = d.frames[d.frameIndex];
		if (dstResource->access == MemoryAccess::Readback) {
			u32 page = 0;
			u64 stagingOffset = 0;
			StagingPage* staging = d.AllocateStaging(frame, size, page, stagingOffset);
			if (!staging) {
				return;
			}
			wgpuCommandEncoderCopyBufferToBuffer(_impl->encoder, source, srcBase + srcOffset, staging->buffer, stagingOffset, size);
			frame.readbacks.push_back({page, stagingOffset, dst, dstOffset, size, 0, 0, 0});
			return;
		}
		u64 dstBase = 0;
		WGPUBuffer destination = d.GPUBufferOf(*dstResource, dstBase);
		if (!destination) {
			return;
		}
		if (source == destination) {
			if (!d.EnsureCopyScratch(size)) {
				return;
			}
			wgpuCommandEncoderCopyBufferToBuffer(_impl->encoder, source, srcBase + srcOffset, d.copyScratch, 0, size);
			wgpuCommandEncoderCopyBufferToBuffer(_impl->encoder, d.copyScratch, 0, destination, dstBase + dstOffset, size);
			return;
		}
		wgpuCommandEncoderCopyBufferToBuffer(_impl->encoder, source, srcBase + srcOffset, destination, dstBase + dstOffset, size);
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
		SLT_CORE_ASSERT_MSG(dstResource->state == ResourceState::TransferDst, "destination must be in TransferDst state");
		if (d.lost || !_impl->encoder) {
			return;
		}
		u64 base = 0;
		WGPUBuffer source = d.GPUBufferOf(*srcResource, base);
		if (!source) {
			return;
		}
		d.EndComputePass(*_impl);
		const u32 block = FormatBlockSize(dstResource->format);
		const u32 blocksX = (static_cast<u32>(std::max(1, dstResource->size.x >> mipLevel)) + block - 1) / block;
		const u32 blocksY = (static_cast<u32>(std::max(1, dstResource->size.y >> mipLevel)) + block - 1) / block;
		WGPUTexelCopyBufferInfo from = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
		from.buffer = source;
		from.layout.offset = base;
		WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		to.texture = dstResource->texture;
		to.mipLevel = mipLevel;
		CopyRows(*_impl, from, to, blocksX * block, blocksY, blocksX * FormatBlockBytes(dstResource->format), block, true);
		++dstResource->contentVersion;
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
		SLT_CORE_ASSERT_MSG(srcResource->state == ResourceState::TransferSrc, "source must be in TransferSrc state");
		if (d.lost || !_impl->encoder) {
			return;
		}
		if (mipLevel >= srcResource->mipLevels || layer >= srcResource->arrayLayers) {
			SLT_LOG_ERROR("Graphics", "CopyTextureToBuffer: mip {} layer {} out of range ({} mip(s), {} layer(s))", mipLevel, layer,
						  srcResource->mipLevels, srcResource->arrayLayers);
			return;
		}
		++dstResource->contentVersion;
		d.EndComputePass(*_impl);
		const u32 block = FormatBlockSize(srcResource->format);
		const u32 blocksX = (static_cast<u32>(std::max(1, srcResource->size.x >> mipLevel)) + block - 1) / block;
		const u32 blocksY = (static_cast<u32>(std::max(1, srcResource->size.y >> mipLevel)) + block - 1) / block;
		const u32 rowBytes = blocksX * FormatBlockBytes(srcResource->format);
		WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		from.texture = srcResource->texture;
		from.mipLevel = mipLevel;
		from.origin = {0, 0, srcResource->dimension == TextureDimension::Texture3D ? 0 : layer};
		from.aspect = IsDepthFormat(srcResource->format) ? WGPUTextureAspect_DepthOnly : WGPUTextureAspect_All;

		FrameContext& frame = d.frames[d.frameIndex];
		if (dstResource->access == MemoryAccess::Readback) {
			const u32 padded = static_cast<u32>(AlignUp(rowBytes, 256));
			u32 page = 0;
			u64 stagingOffset = 0;
			StagingPage* staging = d.AllocateStaging(frame, static_cast<u64>(padded) * blocksY, page, stagingOffset);
			if (!staging) {
				return;
			}
			WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
			to.buffer = staging->buffer;
			to.layout.offset = stagingOffset;
			to.layout.bytesPerRow = padded;
			to.layout.rowsPerImage = blocksY;
			const WGPUExtent3D extent{blocksX * block, blocksY * block, 1};
			wgpuCommandEncoderCopyTextureToBuffer(_impl->encoder, &from, &to, &extent);
			frame.readbacks.push_back({page, stagingOffset, dst, dstOffset, static_cast<u64>(rowBytes) * blocksY, rowBytes, padded, blocksY});
			return;
		}
		u64 base = 0;
		WGPUBuffer destination = d.GPUBufferOf(*dstResource, base);
		if (!destination) {
			return;
		}
		WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
		to.buffer = destination;
		to.layout.offset = base + dstOffset;
		CopyRows(*_impl, to, from, blocksX * block, blocksY, rowBytes, block, false);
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
		if (resource->mipLevels <= 1) {
			resource->state = ResourceState::ShaderResource;
			return;
		}
		if (IsBlockCompressed(resource->format) || !IsColorRenderable(resource->format) || resource->format == Format::R32Uint) {
			SLT_LOG_ERROR("Graphics", "GenerateMips: format {} can't be filtered into levels on a WebGPU device", static_cast<u32>(resource->format));
			return;
		}
		if (!d.lost && _impl->encoder) {
			d.EndComputePass(*_impl);
			d.EncodeMips(_impl->encoder, *resource);
			++resource->contentVersion;
		}
		resource->state = ResourceState::ShaderResource;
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
		if (srcResource->samples <= 1 || dstResource->samples != 1 || srcResource->format != dstResource->format || srcResource->size != dstResource->size ||
			srcResource->format == Format::R32Uint) {
			SLT_LOG_ERROR("Graphics", "ResolveTexture: {}x -> {}x, formats {}/{} (needs a multisample source and a matching single-sample destination)",
						  srcResource->samples, dstResource->samples, static_cast<u32>(srcResource->format), static_cast<u32>(dstResource->format));
			return;
		}
		SLT_CORE_ASSERT_MSG(srcResource->state == ResourceState::TransferSrc, "resolve source must be in TransferSrc state");
		SLT_CORE_ASSERT_MSG(dstResource->state == ResourceState::TransferDst, "resolve destination must be in TransferDst state");
		if (d.lost || !_impl->encoder) {
			return;
		}
		d.EndComputePass(*_impl);
		WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
		attachment.view = d.LevelView(*srcResource, 0, 0);
		attachment.resolveTarget = d.LevelView(*dstResource, 0, 0);
		attachment.loadOp = WGPULoadOp_Load;
		attachment.storeOp = WGPUStoreOp_Store;
		WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
		desc.colorAttachmentCount = 1;
		desc.colorAttachments = &attachment;
		WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(_impl->encoder, &desc);
		wgpuRenderPassEncoderEnd(pass);
		wgpuRenderPassEncoderRelease(pass);
		++dstResource->contentVersion;
	}

	void CommandList::Breadcrumb(const char* name) {
		DeviceImpl& d = *_impl->device;
		if (_audit) {
			_audit->Breadcrumb(name);
		}
		if (d.lost || !name) {
			return;
		}
		const WGPUStringView label = ToStringView(name);
		if (_impl->renderPass) {
			wgpuRenderPassEncoderInsertDebugMarker(_impl->renderPass, label);
		} else if (_impl->computePass) {
			wgpuComputePassEncoderInsertDebugMarker(_impl->computePass, label);
		} else if (_impl->encoder) {
			wgpuCommandEncoderInsertDebugMarker(_impl->encoder, label);
		}
	}

} // namespace Shalltear::RHI
