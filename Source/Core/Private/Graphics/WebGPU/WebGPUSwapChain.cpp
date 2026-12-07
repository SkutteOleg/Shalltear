#include "Graphics/WebGPU/WebGPUInternal.h"

namespace Shalltear::RHI {

	SwapChain* Device::CreateSwapChainForWindow(const NativeSwapChainDesc&) {
		SLT_RHI_ASSERT_MAIN_THREAD(_impl);
		SLT_LOG_ERROR("Graphics", "CreateSwapChainForWindow: no canvas chain on a WebGPU device");
		return nullptr;
	}

	void Device::DestroySwapChain(SwapChain* swapChain) {
		if (!swapChain) {
			return;
		}
		std::erase(_impl->swapChains, swapChain);
		Delete(swapChain->_impl);
		Delete(swapChain);
	}

	TextureHandle SwapChain::AcquireNextImage() {
		return {};
	}

	void SwapChain::Present() {
	}

	void SwapChain::Recreate(Vec2I, bool) {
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
