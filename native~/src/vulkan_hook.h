#pragma once
#include "IUnityGraphics.h"
#include "IUnityGraphicsVulkan.h"

namespace oxrl
{
// Passed to IUnityGraphicsVulkanV2::AddInterceptInitialization.
PFN_vkGetInstanceProcAddr UNITY_INTERFACE_API VulkanInitIntercept(PFN_vkGetInstanceProcAddr getInstanceProcAddr, void* userdata);
} // namespace oxrl
