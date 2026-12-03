#pragma once
// OpenXR state of the provider: instance and system (created in XRSDKPreInit, before Unity's Vulkan device), session,
// reference space, event loop and frame loop. One instance per process.

#include <mutex>

#include <vulkan/vulkan.h>
#ifndef XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_GRAPHICS_API_VULKAN
#endif
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace oxrl
{
struct XrState
{
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace appSpace = XR_NULL_HANDLE;
    XrReferenceSpaceType appSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool running = false;       // between xrBeginSession and xrEndSession
    bool exitRequested = false; // XR_SESSION_STATE_EXITING or LOSS_PENDING: the player should quit (step 4)
    bool frameBegun = false;    // xrBeginFrame called, xrEndFrame not yet
    XrFrameState frameState{XR_TYPE_FRAME_STATE};

    bool hasDebugUtils = false;
    bool hasDepthLayer = false;
    bool hasRefreshRate = false;

    PFN_xrGetVulkanGraphicsRequirements2KHR getGraphicsRequirements2 = nullptr;
    PFN_xrCreateVulkanInstanceKHR createVulkanInstance = nullptr;
    PFN_xrCreateVulkanDeviceKHR createVulkanDevice = nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR getVulkanGraphicsDevice2 = nullptr;

    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE; // the GPU the runtime wants, from xrGetVulkanGraphicsDevice2KHR

    std::mutex mutex; // session, events and frame calls: main thread (lifecycle) and graphics thread (frames)
};

XrState& Xr();

const char* ResultStr(XrResult r);
const char* StateStr(XrSessionState s);

// XRSDKPreInit: instance, system, Vulkan graphics requirements. False when no runtime answers (Monado not running,
// XR_RUNTIME_JSON wrong): the provider then stays passive and the player runs flat.
bool CreateInstance();
void DestroyInstance();

// Display Start / Stop (main thread), once Unity's Vulkan device exists.
bool CreateSession(VkInstance vkInstance, VkPhysicalDevice physicalDevice, VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex);
void DestroySession();

// Graphics thread, once per frame.
void PollEvents();
bool BeginFrame(); // xrWaitFrame + xrBeginFrame when the session runs; false otherwise
void EndFrame();   // xrEndFrame with no layer (step 1); does nothing when no frame was begun

bool IsFocused();
} // namespace oxrl
