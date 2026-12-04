#pragma once
// OpenXR state of the provider: instance and system (created in XRSDKPreInit, before Unity's Vulkan device), session,
// reference space, event loop and frame loop. One instance per process.

#include <cstdint>
#include <mutex>
#include <vector>

#include <time.h>
#include <vulkan/vulkan.h>
#ifndef XR_USE_TIMESPEC
#define XR_USE_TIMESPEC
#endif
#ifndef XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_GRAPHICS_API_VULKAN
#endif
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace oxrl
{
// A color swapchain: one per eye in multi-pass, or one with 2 array layers (left, right) in single-pass instanced.
struct EyeSwapchain
{
    XrSwapchain handle = XR_NULL_HANDLE;
    uint32_t width = 0, height = 0;
    std::vector<XrSwapchainImageVulkan2KHR> images;
    uint32_t index = 0;    // image acquired for the current frame
    bool acquired = false; // between xrAcquireSwapchainImage and xrReleaseSwapchainImage
};

struct XrState
{
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace appSpace = XR_NULL_HANDLE;
    XrSpace viewSpace = XR_NULL_HANDLE; // the head: VIEW reference space
    XrReferenceSpaceType appSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool running = false;       // between xrBeginSession and xrEndSession
    bool exitRequested = false; // EXITING, LOSS_PENDING, instance loss or a lost session: the player quits (OpenXRLinux_ExitRequested)
    bool frameBegun = false;    // xrBeginFrame called, xrEndFrame not yet
    XrFrameState frameState{XR_TYPE_FRAME_STATE};

    // swapchains (created with the session)
    int64_t colorFormat = 0; // VkFormat
    bool singlePass = false; // multi-pass (default); OXRL_SINGLEPASS=1 for single-pass instanced (experimental, see display_provider.cpp)
    EyeSwapchain eyes[2];   // single-pass: eyes[0] only

    // the current frame, filled by BeginFrame when the runtime asks to render
    bool frameRendering = false; // views located and both images acquired: EndFrame submits a projection layer
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; // eyes in the app space
    XrPosef head{{0, 0, 0, 1}, {0, 0, 0}};             // VIEW space in the app space
    bool headValid = false;
    uint64_t frameCount = 0;

    bool hasDebugUtils = false;
    bool hasDepthLayer = false;
    bool hasRefreshRate = false;
    bool hasTimespec = false; // XR_KHR_convert_timespec_time: frame timing in the runtime's clock
    PFN_xrConvertTimespecTimeToTimeKHR timespecToTime = nullptr;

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
// xrWaitFrame + xrBeginFrame when the session runs, then when the runtime asks to render: xrLocateViews, the head pose and both
// swapchain images acquired (XrState::frameRendering). False when no frame was begun.
bool BeginFrame();
// xrReleaseSwapchainImage and xrEndFrame with the projection layer (no layer when the frame was not rendered).
void EndFrame();

// A copy of the current frame, for the display provider (graphics thread).
struct FrameInfo
{
    bool rendering = false;
    bool singlePass = false;
    XrView views[2];
    XrPosef head;
    uint32_t width[2], height[2];
    uint32_t imageIndex[2];
    uint64_t frameCount = 0;
};
FrameInfo CurrentFrame();
// Rendering mode, read once from OXRL_SINGLEPASS (set before the session is created).
bool SinglePass();
// Image count and VkImage of a swapchain (0..1 in multi-pass, 0 only in single-pass; empty when none).
std::vector<VkImage> EyeImages(int swapchain);
bool ColorFormatIsBGRA();
bool ColorFormatIsSRGB();

// The latest head pose in the app space (input provider, main thread).
bool LatestHead(XrPosef& head, XrView views[2]);

bool IsFocused();
// Marks the session as unusable after a call returned `r` (session or instance lost): no more frames, the player quits.
void CheckLost(XrResult r, const char* call);
} // namespace oxrl
