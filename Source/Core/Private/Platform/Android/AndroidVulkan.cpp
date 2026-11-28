#include "Graphics/Vulkan/VulkanPlatform.h"

#include "Platform/Android/AndroidFrameTimeline.h"

#include <android/native_window.h>
#include <vulkan/vulkan_android.h>

namespace Shalltear::RHI::VulkanPlatform {

	namespace {

		constexpr const char* SURFACE_EXTENSIONS[] = {"VK_KHR_android_surface"};

	} // anonymous namespace

	const char* GetLoaderLibraryName() {
		return "libvulkan.so";
	}

	std::span<const char* const> GetSurfaceExtensions() {
		return SURFACE_EXTENSIONS;
	}

	bool QueueFamilyPresents(VkInstance, VkPhysicalDevice, u32) {
		return true;
	}

	VkResult CreateSurface(VkInstance instance, const NativeWindowHandle& window, VkSurfaceKHR* outSurface) {
		if (window.system != NativeWindowSystem::Android || !window.window) {
			return VK_ERROR_EXTENSION_NOT_PRESENT;
		}
		PFN_vkGetInstanceProcAddr getProc = VulkanLoader::GetInstanceProcAddrFn();
		auto createSurface = getProc ? reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(getProc(instance, "vkCreateAndroidSurfaceKHR")) : nullptr;
		if (!createSurface) {
			return VK_ERROR_EXTENSION_NOT_PRESENT;
		}
		VkAndroidSurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
		surfaceInfo.window = static_cast<ANativeWindow*>(window.window);
		return createSurface(instance, &surfaceInfo, nullptr, outSurface);
	}

	bool HasFrameClock() {
		return Android::GetFrameClock() != nullptr;
	}

	i64 GetClockNanos() {
		return Android::GetMonotonicNanos();
	}

	i64 ChoosePresentTime(i64 readyNanos, i64 intervalNanos) {
		Android::FrameClock* clock = Android::GetFrameClock();
		return clock ? clock->ChoosePresentTime(readyNanos, intervalNanos) : 0;
	}

	bool WaitForFrameVsync(i64 dueNanos, i64 timeoutNanos) {
		Android::FrameClock* clock = Android::GetFrameClock();
		return clock && clock->WaitForVsync(dueNanos, timeoutNanos);
	}

} // namespace Shalltear::RHI::VulkanPlatform
