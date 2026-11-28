#include "Graphics/Vulkan/VulkanPlatform.h"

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

	VkResult CreateSurface(VkInstance, const NativeWindowHandle&, VkSurfaceKHR*) {
		return VK_ERROR_EXTENSION_NOT_PRESENT;
	}

} // namespace Shalltear::RHI::VulkanPlatform
