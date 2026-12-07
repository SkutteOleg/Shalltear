#include "Graphics/WebGPU/WebGPUInternal.h"

#include "Shalltear/Core/Memory.h"

#include <algorithm>

extern "C" double ShalltearHostAwaitFrame(double timeoutMilliseconds);

namespace Shalltear::RHI {

	namespace {

		constexpr double FRAME_WAIT_MS = 100.0;

		Format FormatOf(WGPUTextureFormat format) {
			switch (format) {
			case WGPUTextureFormat_RGBA8Unorm:
				return Format::RGBA8Unorm;
			case WGPUTextureFormat_BGRA8Unorm:
				return Format::BGRA8Unorm;
			default:
				return Format::Unknown;
			}
		}

		const char* SelectorOf(const SwapChainImpl& chain) {
			return static_cast<const char*>(chain.window.window);
		}

	} // anonymous namespace

	bool DeviceImpl::CreateSurface(SwapChainImpl& chain) {
		WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
		canvas.selector = ToStringView(SelectorOf(chain));
		WGPUSurfaceDescriptor desc = WGPU_SURFACE_DESCRIPTOR_INIT;
		desc.nextInChain = &canvas.chain;
		chain.surface = wgpuInstanceCreateSurface(instance, &desc);
		if (!chain.surface) {
			SLT_LOG_ERROR("Graphics", "CreateSwapChainForWindow: canvas '{}' gave no WebGPU context", SelectorOf(chain));
			return false;
		}
		WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
		if (wgpuSurfaceGetCapabilities(chain.surface, adapter, &capabilities) == WGPUStatus_Success && capabilities.formatCount > 0) {
			chain.surfaceFormat = capabilities.formats[0];
		}
		wgpuSurfaceCapabilitiesFreeMembers(capabilities);
		chain.format = FormatOf(chain.surfaceFormat);
		if (chain.format == Format::Unknown) {
			SLT_LOG_ERROR("Graphics", "CreateSwapChainForWindow: the browser's canvas format {} has no RHI form", static_cast<u32>(chain.surfaceFormat));
			wgpuSurfaceRelease(chain.surface);
			chain.surface = nullptr;
			return false;
		}
		return true;
	}

	void DeviceImpl::ConfigureSurface(SwapChainImpl& chain) {
		if (lost || !chain.surface || chain.size.x <= 0 || chain.size.y <= 0) {
			return;
		}
		WGPUSurfaceConfiguration configuration = WGPU_SURFACE_CONFIGURATION_INIT;
		configuration.device = device;
		configuration.format = chain.surfaceFormat;
		configuration.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst;
		configuration.width = static_cast<u32>(chain.size.x);
		configuration.height = static_cast<u32>(chain.size.y);
		configuration.alphaMode = WGPUCompositeAlphaMode_Opaque;
		configuration.presentMode = WGPUPresentMode_Fifo;
		wgpuSurfaceConfigure(chain.surface, &configuration);
		chain.configured = true;
	}

	TextureHandle DeviceImpl::CreateChainImage(const SwapChainImpl& chain) {
		if (chain.size.x <= 0 || chain.size.y <= 0) {
			return {};
		}
		TextureResource created;
		created.size = chain.size;
		created.format = chain.format;
		created.usage = TextureUsage::RenderTarget | TextureUsage::TransferSrc;
		if (!lost && !CreateTextureObjects(created, "Canvas image") && !lost) {
			return {};
		}
		auto [index, generation] = textures.Acquire();
		textures.slots[index].resource = std::move(created);
		return TextureHandle{index, generation};
	}

	void DeviceImpl::DestroyChainImage(SwapChainImpl& chain) {
		if (TextureResource* resource = textures.Resolve(chain.image)) {
			DeletionQueue& queue = DeletionQueueForDestroy();
			ReleaseTextureViews(*resource, queue);
			if (resource->texture) {
				queue.textures.push_back(resource->texture);
			}
			*resource = TextureResource{};
			textures.Release(chain.image.index);
		}
		chain.image = {};
	}

	void DeviceImpl::UnconfigureSurfaces() {
		for (SwapChain* swapChain : swapChains) {
			SwapChainImpl& chain = *swapChain->_impl;
			chain.acquired = false;
			chain.presented = false;
			if (chain.configured) {
				wgpuSurfaceUnconfigure(chain.surface);
				chain.configured = false;
			}
		}
	}

	void DeviceImpl::ConfigureSurfaces() {
		for (SwapChain* swapChain : swapChains) {
			ConfigureSurface(*swapChain->_impl);
		}
	}

	void DeviceImpl::EncodeSwapChainPresents(WGPUCommandEncoder encoder, Vector<WGPUTexture>& presentedTextures) {
		if (lost || !encoder) {
			return;
		}
		for (SwapChain* swapChain : swapChains) {
			SwapChainImpl& chain = *swapChain->_impl;
			if (!chain.acquired || chain.presented || !chain.configured) {
				continue;
			}
			TextureResource* image = textures.Resolve(chain.image);
			if (!image || !image->texture) {
				continue;
			}
			// canvas texture stays valid because no wait occurs between here and queue submit
			WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
			wgpuSurfaceGetCurrentTexture(chain.surface, &current);
			if (current.texture && (current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
									current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
				WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				source.texture = image->texture;
				WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
				destination.texture = current.texture;
				const WGPUExtent3D extent{std::min(static_cast<u32>(image->size.x), wgpuTextureGetWidth(current.texture)),
										  std::min(static_cast<u32>(image->size.y), wgpuTextureGetHeight(current.texture)), 1};
				wgpuCommandEncoderCopyTextureToTexture(encoder, &source, &destination, &extent);
				chain.presented = true;
				presentedTextures.push_back(current.texture);
			} else if (current.texture) {
				wgpuTextureRelease(current.texture);
			}
		}
	}

	FrameSync DeviceImpl::SyncFrame(std::span<SwapChain* const> presented) {
		FrameSync sync;
		if (presented.empty()) {
			return sync;
		}
		DeviceImpl& d = *presented[0]->_impl->device;
		SLT_RHI_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "SyncFrame must be called after EndFrame");
		sync.waitable = static_cast<u32>(presented.size());
		// canvas shown only once this thread returns to its event loop
		if (ShalltearHostAwaitFrame(FRAME_WAIT_MS) >= 0.0) {
			sync.synced = sync.waitable;
		}
		return sync;
	}

	FrameSync SyncFrame(std::span<SwapChain* const> presented, f64, u64) {
		return DeviceImpl::SyncFrame(presented);
	}

	SwapChain* Device::CreateSwapChainForWindow(const NativeSwapChainDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (desc.window.system != NativeWindowSystem::Web || !desc.window.window) {
			SLT_LOG_ERROR("Graphics", "CreateSwapChainForWindow: a WebGPU device presents to a canvas only");
			return nullptr;
		}
		SwapChainImpl* chain = New<SwapChainImpl>(MemTag::Graphics);
		chain->device = impl;
		chain->window = desc.window;
		chain->size = desc.sizePx;
		if (!impl->CreateSurface(*chain)) {
			Delete(chain);
			return nullptr;
		}
		impl->ConfigureSurface(*chain);
		chain->image = impl->CreateChainImage(*chain);

		SwapChain* swapChain = New<SwapChain>(MemTag::Graphics);
		swapChain->_impl = chain;
		impl->swapChains.push_back(swapChain);
		return swapChain;
	}

	void Device::DestroySwapChain(SwapChain* swapChain) {
		DeviceImpl* impl = _impl;
		SLT_RHI_ASSERT_MAIN_THREAD(impl);
		if (!swapChain) {
			return;
		}
		SwapChainImpl* chain = swapChain->_impl;
		impl->DestroyChainImage(*chain);
		if (chain->surface) {
			if (chain->configured) {
				wgpuSurfaceUnconfigure(chain->surface);
			}
			wgpuSurfaceRelease(chain->surface);
		}
		std::erase(impl->swapChains, swapChain);
		Delete(chain);
		Delete(swapChain);
	}

	TextureHandle SwapChain::AcquireNextImage() {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_RHI_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(d.inFrame, "AcquireNextImage outside BeginFrame/EndFrame");
		SLT_CORE_ASSERT_MSG(!chain.acquired, "AcquireNextImage called twice in one frame");
		if (d.lost || !chain.surface) {
			return {};
		}
		if (!chain.configured) {
			d.ConfigureSurface(chain);
			if (!chain.configured) {
				return {};
			}
		}
		if (!d.textures.Resolve(chain.image)) {
			chain.image = d.CreateChainImage(chain);
		}
		TextureResource* image = d.textures.Resolve(chain.image);
		if (!image || !image->texture) {
			return {};
		}
		image->state = ResourceState::Undefined;
		chain.acquired = true;
		chain.presented = false;
		return chain.image;
	}

	void SwapChain::Present() {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_RHI_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "Present must be called after EndFrame");
		if (!chain.acquired) {
			return;
		}
		const bool alreadyPresented = chain.presented;
		chain.acquired = false;
		chain.presented = false;
		if (alreadyPresented) {
			return;
		}
		TextureResource* image = d.textures.Resolve(chain.image);
		if (d.lost || !chain.configured || !image || !image->texture) {
			return;
		}
		// bloody canvas texture valid only until next wait (error scopes too)
		WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
		wgpuSurfaceGetCurrentTexture(chain.surface, &current);
		if (current.texture && (current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
								current.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
			WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			source.texture = image->texture;
			WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
			destination.texture = current.texture;
			const WGPUExtent3D extent{std::min(static_cast<u32>(image->size.x), wgpuTextureGetWidth(current.texture)),
									  std::min(static_cast<u32>(image->size.y), wgpuTextureGetHeight(current.texture)), 1};
			WGPUCommandEncoder encoder = d.BeginImmediate();
			wgpuCommandEncoderCopyTextureToTexture(encoder, &source, &destination, &extent);
			d.SubmitImmediate(encoder, false);
		}
		if (current.texture) {
			wgpuTextureRelease(current.texture);
		}
	}

	void SwapChain::Recreate(Vec2I newSizePx, bool) {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_RHI_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "Recreate mid-frame is illegal");
		chain.size = newSizePx;
		chain.acquired = false;
		chain.presented = false;
		d.DestroyChainImage(chain);
		chain.image = d.CreateChainImage(chain);
		d.ConfigureSurface(chain);
	}

	Format SwapChain::GetFormat() const {
		return _impl->format;
	}

	Vec2I SwapChain::GetSize() const {
		return _impl->size;
	}

	bool SwapChain::GetVSync() const {
		return true;
	}

	SurfaceRotation SwapChain::GetRotation() const {
		return SurfaceRotation::None;
	}

	void SwapChain::SimulateRotation(SurfaceRotation) {
	}

} // namespace Shalltear::RHI
