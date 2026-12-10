#include "Graphics/Metal/MetalInternal.h"

namespace Shalltear::RHI {

	void DeviceImpl::ReleaseAllObjects() {
		for (SwapChain* swapChain : swapChains) {
			if (swapChain && swapChain->_impl) {
				ReleaseSwapChainDrawable(*swapChain->_impl);
			}
		}
		for (u32 i = 1; i < buffers.slots.size(); ++i) {
			if (buffers.slots[i].alive) {
				BufferResource& r = buffers.slots[i].resource;
				r.buffer = nil;
				r.mapped = nullptr;
				r.deviceAddress = 0;
				r.residentSinceEpoch = 0;
			}
		}
		for (u32 i = 1; i < textures.slots.size(); ++i) {
			if (textures.slots[i].alive) {
				TextureResource& r = textures.slots[i].resource;
				r.texture = nil;
				r.view = nil;
				r.residentSinceEpoch = 0;
			}
		}
		for (u32 i = 1; i < samplers.slots.size(); ++i) {
			if (samplers.slots[i].alive) {
				samplers.slots[i].resource.sampler = nil;
			}
		}
		for (u32 i = 1; i < pipelines.slots.size(); ++i) {
			if (pipelines.slots[i].alive) {
				PipelineResource& r = pipelines.slots[i].resource;
				r.renderState = nil;
				r.depthStencilState = nil;
				r.computeState = nil;
			}
		}
		residentListDirty = true;
		++residentRemovalEpoch;
	}

	void DeviceImpl::MarkLost(const char* call) {
		if (lost) {
			return;
		}
		lost = true;
		lossSimulated = call == nullptr;
		const auto now = std::chrono::steady_clock::now();
		lostAt = now;
		if (lossSimulated) {
			nextRebuild = now;
			SLT_LOG_WARN("Graphics", "device loss simulated");
			return;
		}
		const u32 inWindow = losses.Note(static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(now - created).count()));
		const u64 delayMs = RebuildDelayMs(inWindow);
		nextRebuild = now + std::chrono::milliseconds(delayMs);
		SLT_LOG_ERROR("Graphics", "device lost ({}, {} loss(es) in last {} s). Rebuilding in {} s", call, inWindow,
					  LOSS_WINDOW_MS / 1000, delayMs / 1000);
	}

	bool Device::IsLost() const {
		return _impl->lost;
	}

	u32 Device::GetFailedRebuildCount() const {
		return _impl->failedRebuilds;
	}

	void Device::SimulateLoss(u32 failedRebuilds) {
		SLT_MTL_ASSERT_MAIN_THREAD(_impl);
		_impl->simulatedRebuildFailures = failedRebuilds;
		_impl->MarkLost(nullptr);
	}

	bool Device::Recover() {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		SLT_CORE_ASSERT_MSG(!impl->inFrame, "Recover inside a frame");
		if (!impl->lost) {
			return true;
		}
		const auto started = std::chrono::steady_clock::now();
		if (started < impl->nextRebuild) {
			return false;
		}
		const auto lostAt = impl->lostAt;

		if (impl->simulatedRebuildFailures > 0) {
			--impl->simulatedRebuildFailures;
			impl->rebuildFailure = "simulated";
			impl->nextRebuild = started + std::chrono::milliseconds(REBUILD_RETRY_MS);
			++impl->failedRebuilds;
			if (LogsFailedRebuild(impl->failedRebuilds)) {
				SLT_LOG_WARN("Graphics", "couldn't rebuild device ({}, {} attempt(s) in {} s). Retrying", impl->rebuildFailure, impl->failedRebuilds,
							 std::chrono::duration_cast<std::chrono::seconds>(started - lostAt).count());
			}
			return false;
		}

		WaitIdle();
		u32 savedNextSlot[TABLE_BINDING_COUNT]{};
		Vector<u32> savedFreeSlots[TABLE_BINDING_COUNT] = {
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
			Vector<u32>{GetMemoryResource(MemTag::Graphics)},
		};
		for (u32 b = 0; b < TABLE_BINDING_COUNT; ++b) {
			savedNextSlot[b] = impl->table.nextSlot[b];
			savedFreeSlots[b] = impl->table.freeSlots[b];
		}
		// retain pre-loss buffers across re-allocation so recovered DeviceAddress buffers get distinct GPU addresses
		Vector<__strong id<MTLBuffer>> retiredBuffers{GetMemoryResource(MemTag::Graphics)};
		for (u32 i = 1; i < impl->buffers.slots.size(); ++i) {
			if (impl->buffers.slots[i].alive && impl->buffers.slots[i].resource.buffer) {
				retiredBuffers.push_back(impl->buffers.slots[i].resource.buffer);
			}
		}
		impl->ReleaseAllObjects();
		impl->DestroyCore();

		bool rebuilt = impl->CreateCore();
		if (rebuilt) {
			for (u32 b = 0; b < TABLE_BINDING_COUNT; ++b) {
				impl->table.nextSlot[b] = savedNextSlot[b];
				impl->table.freeSlots[b] = std::move(savedFreeSlots[b]);
			}
			impl->lost = false;
			for (u32 i = 1; i < impl->buffers.slots.size() && rebuilt; ++i) {
				if (impl->buffers.slots[i].alive) {
					rebuilt = impl->CreateBufferObject(impl->buffers.slots[i].resource, "RecoveredBuffer");
				}
			}
			retiredBuffers.clear();
			for (u32 i = 1; i < impl->textures.slots.size() && rebuilt; ++i) {
				if (impl->textures.slots[i].alive && !impl->textures.slots[i].resource.external) {
					TextureResource& tex = impl->textures.slots[i].resource;
					rebuilt = impl->CreateTextureObjects(tex, "RecoveredTexture");
					if (rebuilt && tex.tableIndex != TABLE_NONE) {
						impl->WriteTableSlot(TableBindingOf(tex.dimension), tex.tableIndex, tex.view.gpuResourceID._impl);
					}
				}
			}
			for (u32 i = 1; i < impl->samplers.slots.size() && rebuilt; ++i) {
				if (impl->samplers.slots[i].alive) {
					SamplerResource& samp = impl->samplers.slots[i].resource;
					rebuilt = impl->CreateSamplerObject(samp);
					if (rebuilt && samp.tableIndex != TABLE_NONE) {
						impl->WriteTableSlot(TABLE_SAMPLERS_BINDING, samp.tableIndex, samp.sampler.gpuResourceID._impl);
					}
				}
			}
			for (SwapChain* swapChain : impl->swapChains) {
				if (swapChain && swapChain->_impl) {
					ConfigureMetalLayer(*swapChain->_impl);
				}
			}
			impl->residentListDirty = true;
		}

		if (!rebuilt) {
			impl->ReleaseAllObjects();
			impl->DestroyCore();
			impl->lost = true;
			impl->lostAt = lostAt;
			impl->nextRebuild = started + std::chrono::milliseconds(REBUILD_RETRY_MS);
			++impl->failedRebuilds;
			if (LogsFailedRebuild(impl->failedRebuilds)) {
				SLT_LOG_WARN("Graphics", "couldn't rebuild device ({}, {} attempt(s) in {} s). Retrying", impl->rebuildFailure, impl->failedRebuilds,
							 std::chrono::duration_cast<std::chrono::seconds>(started - lostAt).count());
			}
			return false;
		}

		impl->failedRebuilds = 0;
		impl->deadPipelineWarned = false;
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
		SLT_LOG_INFO("Graphics", "device rebuilt in {} ms ({} buffer(s), {} texture(s), {} sampler(s), {} swapchain(s))", elapsed.count(),
					 impl->buffers.liveCount, impl->textures.liveCount, impl->samplers.liveCount, impl->swapChains.size());
		return true;
	}

} // namespace Shalltear::RHI
