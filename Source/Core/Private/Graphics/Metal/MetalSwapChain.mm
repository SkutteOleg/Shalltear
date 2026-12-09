#include "Graphics/Metal/MetalInternal.h"

#include "Shalltear/Core/Memory.h"

#include <chrono>
#include <cmath>

namespace Shalltear::RHI {

	namespace {

		Vec2I NativeExtent(Vec2I upright, SurfaceRotation rotation) {
			if (rotation == SurfaceRotation::Rotate90 || rotation == SurfaceRotation::Rotate270) {
				return {upright.y, upright.x};
			}
			return upright;
		}

	} // anonymous namespace

	bool ConfigureMetalLayer(SwapChainImpl& chain) {
		if (!chain.layer || !chain.device || !chain.device->device) {
			return false;
		}
		chain.rotation = chain.simulatedRotation;
		chain.size = NativeExtent(chain.nativeSize, chain.rotation);
		chain.layer.device = chain.device->device;
		chain.layer.pixelFormat = ToMetalPixelFormat(chain.format);
		// readback / screen capture needs CopyTextureToBuffer from swapchain images
		chain.layer.framebufferOnly = NO;
		if (chain.nativeSize.x > 0 && chain.nativeSize.y > 0) {
			chain.layer.drawableSize = CGSizeMake(static_cast<CGFloat>(chain.nativeSize.x), static_cast<CGFloat>(chain.nativeSize.y));
		}
#if !TARGET_OS_IPHONE
		if ([chain.layer respondsToSelector:@selector(setDisplaySyncEnabled:)]) {
			chain.layer.displaySyncEnabled = chain.vsync ? YES : NO;
		}
#endif
		chain.layer.maximumDrawableCount = 3;
		chain.needsRecreate = false;
		return true;
	}

	void ReleaseSwapChainDrawable(SwapChainImpl& chain) {
		if (chain.currentImage.IsValid() && chain.device) {
			if (TextureResource* resource = chain.device->textures.Resolve(chain.currentImage)) {
				*resource = TextureResource{};
				chain.device->textures.Release(chain.currentImage.index);
			}
			chain.currentImage = {};
		}
		chain.currentDrawable = nil;
		chain.acquired = false;
	}

	SwapChain* Device::CreateSwapChainForWindow(const NativeSwapChainDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if ((desc.window.system != NativeWindowSystem::Cocoa && desc.window.system != NativeWindowSystem::UIKit) || !desc.window.window) {
			SLT_LOG_ERROR("Graphics", "CreateSwapChainForWindow: Metal swapchain requires a CAMetalLayer");
			return nullptr;
		}

		SwapChainImpl* chain = New<SwapChainImpl>(MemTag::Graphics);
		chain->device = impl;
		chain->window = desc.window;
		chain->layer = (__bridge CAMetalLayer*)desc.window.window;
		chain->format = Format::BGRA8Unorm;
		chain->nativeSize = desc.sizePx;
		chain->size = desc.sizePx;
		chain->vsync = desc.vsync;
		if (!impl->lost) {
			ConfigureMetalLayer(*chain);
		}

		SwapChain* swapChain = New<SwapChain>(MemTag::Graphics);
		swapChain->_impl = chain;
		impl->swapChains.push_back(swapChain);
		return swapChain;
	}

	void Device::DestroySwapChain(SwapChain* swapChain) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if (!swapChain) {
			return;
		}
		SwapChainImpl* chain = swapChain->_impl;
		ReleaseSwapChainDrawable(*chain);
		chain->layer = nil;
		std::erase(impl->swapChains, swapChain);
		Delete(chain);
		Delete(swapChain);
	}

	TextureHandle SwapChain::AcquireNextImage() {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(d.inFrame, "AcquireNextImage outside BeginFrame/EndFrame");
		SLT_CORE_ASSERT_MSG(!chain.acquired, "AcquireNextImage called twice in one frame");
		if (d.lost || !chain.layer || chain.nativeSize.x <= 0 || chain.nativeSize.y <= 0) {
			return {};
		}
		if (chain.needsRecreate) {
			ConfigureMetalLayer(chain);
		} else {
			const CGSize drawableSize = chain.layer.drawableSize;
			const Vec2I layerNative{static_cast<i32>(std::lround(drawableSize.width)),
									static_cast<i32>(std::lround(drawableSize.height))};
			if (layerNative.x > 0 && layerNative.y > 0 && layerNative != chain.nativeSize) {
				chain.nativeSize = layerNative;
				chain.size = NativeExtent(layerNative, chain.rotation);
			}
		}
		@autoreleasepool {
			id<CAMetalDrawable> drawable = [chain.layer nextDrawable];
			if (!drawable || !drawable.texture) {
				return {};
			}
			chain.currentDrawable = drawable;
			id<MTLTexture> tex = drawable.texture;

			TextureResource created;
			created.texture = tex;
			created.view = tex;
			created.size = {static_cast<i32>(tex.width), static_cast<i32>(tex.height)};
			created.format = chain.format;
			created.usage = TextureUsage::RenderTarget | TextureUsage::TransferSrc;
			created.mipLevels = 1;
			created.samples = 1;
			created.arrayLayers = 1;
			created.depth = 1;
			created.dimension = TextureDimension::Texture2D;
			created.state = ResourceState::Undefined;
			created.external = true;

			auto [index, generation] = d.textures.Acquire();
			d.textures.slots[index].resource = std::move(created);
			chain.currentImage = TextureHandle{index, generation};
			chain.acquired = true;
			return chain.currentImage;
		}
	}

	void SwapChain::Present() {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "Present must be called after EndFrame");
		if (!chain.acquired || !chain.currentDrawable) {
			ReleaseSwapChainDrawable(chain);
			return;
		}
		@autoreleasepool {
			id<CAMetalDrawable> drawable = chain.currentDrawable;
			std::shared_ptr<PresentSyncState> syncState = chain.presentSync;
			u64 presentId = 0;
			{
				std::lock_guard lock(syncState->mutex);
				presentId = ++syncState->submitted;
			}
			auto markPresented = [syncState, presentId]() {
				std::lock_guard lock(syncState->mutex);
				if (presentId > syncState->completed) {
					syncState->completed = presentId;
				}
				syncState->cv.notify_all();
			};
#if !TARGET_OS_SIMULATOR
			[drawable addPresentedHandler:^(id<MTLDrawable>) {
			  markPresented();
			}];
#endif

			if (!d.lost && d.queue) {
				id<MTLCommandBuffer> cmdBuf = [d.queue commandBuffer];
#if TARGET_OS_SIMULATOR
				[cmdBuf addCompletedHandler:^(id<MTLCommandBuffer>) {
				  markPresented();
				}];
#endif
				[cmdBuf presentDrawable:drawable];
				[cmdBuf commit];
			} else {
				markPresented();
			}
			ReleaseSwapChainDrawable(chain);
		}
	}

	void SwapChain::Recreate(Vec2I newSizePx, bool vsync) {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		chain.nativeSize = newSizePx;
		chain.size = NativeExtent(newSizePx, chain.rotation);
		chain.vsync = vsync;
		if (!d.lost) {
			ConfigureMetalLayer(chain);
		} else {
			chain.needsRecreate = true;
		}
	}

	Format SwapChain::GetFormat() const {
		return _impl->format;
	}

	Vec2I SwapChain::GetSize() const {
		return _impl->size;
	}

	bool SwapChain::GetVSync() const {
		return _impl->vsync;
	}

	SurfaceRotation SwapChain::GetRotation() const {
		return _impl->rotation;
	}

	void SwapChain::SimulateRotation(SurfaceRotation rotation) {
		_impl->simulatedRotation = rotation;
		_impl->needsRecreate = true;
	}

	FrameSync DeviceImpl::SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds, u64) {
		FrameSync sync;
		if (presented.empty()) {
			return sync;
		}
		DeviceImpl& d = *presented[0]->_impl->device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "SyncFrame must be called after EndFrame");
		const f64 timeoutSec = PresentWaitTimeout(refreshSeconds > 0.0 ? refreshSeconds : 1.0 / 60.0);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(timeoutSec);

		for (SwapChain* swapChain : presented) {
			SwapChainImpl& chain = *swapChain->_impl;
			if (!chain.vsync || !d.supportsDisplaySync) {
				continue;
			}
			++sync.waitable;
			PresentSyncState& syncState = *chain.presentSync;
			std::unique_lock lock(syncState.mutex);
			const u64 target = syncState.submitted > 0 ? syncState.submitted - 1 : 0;
			if (target == 0 || syncState.completed >= target) {
				++sync.synced;
				continue;
			}
			if (syncState.cv.wait_until(lock, deadline, [&] { return syncState.completed >= target; })) {
				++sync.synced;
			}
		}
		return sync;
	}

	FrameSync SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds, u64 frameStartTicks) {
		return DeviceImpl::SyncFrame(presented, refreshSeconds, frameStartTicks);
	}

} // namespace Shalltear::RHI
