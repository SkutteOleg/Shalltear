#pragma once

#include "Graphics/Vulkan/VulkanLoader.h"

#include "Shalltear/Core/NativeWindow.h"

#include <span>

namespace Shalltear::RHI::VulkanPlatform {

	const char* GetLoaderLibraryName();

	std::span<const char* const> GetSurfaceExtensions();

	bool QueueFamilyPresents(VkInstance instance, VkPhysicalDevice physical, u32 family);

	// VK_ERROR_EXTENSION_NOT_PRESENT when window's system has no enabled extension
	VkResult CreateSurface(VkInstance instance, const NativeWindowHandle& window, VkSurfaceKHR* outSurface);

	bool HasFrameClock();
	// nanoseconds on the clock of desired present times
	i64 GetClockNanos();
	i64 ChoosePresentTime(i64 readyNanos, i64 intervalNanos);
	bool WaitForFrameVsync(i64 dueNanos, i64 timeoutNanos);

} // namespace Shalltear::RHI::VulkanPlatform
