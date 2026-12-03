#include "xr.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#include "log.h"

namespace oxrl
{
XrState& Xr()
{
    static XrState s;
    return s;
}

const char* ResultStr(XrResult r)
{
    static thread_local char buf[XR_MAX_RESULT_STRING_SIZE];
    if (Xr().instance != XR_NULL_HANDLE && XR_SUCCEEDED(xrResultToString(Xr().instance, r, buf))) return buf;
    snprintf(buf, sizeof(buf), "XrResult(%d)", (int)r);
    return buf;
}

const char* StateStr(XrSessionState s)
{
    switch (s)
    {
    case XR_SESSION_STATE_IDLE: return "IDLE";
    case XR_SESSION_STATE_READY: return "READY";
    case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
    case XR_SESSION_STATE_VISIBLE: return "VISIBLE";
    case XR_SESSION_STATE_FOCUSED: return "FOCUSED";
    case XR_SESSION_STATE_STOPPING: return "STOPPING";
    case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
    case XR_SESSION_STATE_EXITING: return "EXITING";
    default: return "UNKNOWN";
    }
}

#define XR_CHECK(CALL)                                                       \
    do                                                                       \
    {                                                                        \
        XrResult r_ = (CALL);                                                \
        if (XR_FAILED(r_))                                                   \
        {                                                                    \
            LogError("%s failed: %s", #CALL, ResultStr(r_));                 \
            return false;                                                    \
        }                                                                    \
    } while (0)

template <typename PFN>
static bool GetProc(const char* name, PFN& out)
{
    XrResult r = xrGetInstanceProcAddr(Xr().instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&out));
    if (XR_FAILED(r) || !out)
    {
        LogError("xrGetInstanceProcAddr(%s) failed: %s", name, ResultStr(r));
        return false;
    }
    return true;
}

bool CreateInstance()
{
    XrState& x = Xr();
    if (x.instance != XR_NULL_HANDLE) return true;

    uint32_t count = 0;
    XrResult r = xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
    if (XR_FAILED(r))
    {
        LogError("no OpenXR runtime (xrEnumerateInstanceExtensionProperties: %d); is Monado running and XR_RUNTIME_JSON set?", (int)r);
        return false;
    }
    std::vector<XrExtensionProperties> props(count, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, count, &count, props.data());
    bool hasVk2 = false;
    for (const auto& p : props)
    {
        if (!strcmp(p.extensionName, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) hasVk2 = true;
        if (!strcmp(p.extensionName, XR_EXT_DEBUG_UTILS_EXTENSION_NAME)) x.hasDebugUtils = true;
        if (!strcmp(p.extensionName, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME)) x.hasDepthLayer = true;
        if (!strcmp(p.extensionName, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) x.hasRefreshRate = true;
    }
    if (!hasVk2)
    {
        LogError("the runtime has no %s", XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
        return false;
    }
    std::vector<const char*> exts{XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    if (x.hasDepthLayer) exts.push_back(XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME);
    if (x.hasRefreshRate) exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);

    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    // the application name: the executable name without its extension (MyApp.x86_64 -> MyApp)
    strncpy(ci.applicationInfo.applicationName, program_invocation_short_name, XR_MAX_APPLICATION_NAME_SIZE - 1);
    if (char* dot = strrchr(ci.applicationInfo.applicationName, '.')) *dot = 0;
    ci.applicationInfo.applicationVersion = 1;
    strncpy(ci.applicationInfo.engineName, "Unity (unity-openxr-linux)", XR_MAX_ENGINE_NAME_SIZE - 1);
    ci.applicationInfo.engineVersion = 1;
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = (uint32_t)exts.size();
    ci.enabledExtensionNames = exts.data();
    XR_CHECK(xrCreateInstance(&ci, &x.instance));

    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(x.instance, &ip);
    Log("instance: runtime %s %u.%u.%u; depth layer %s, refresh rate %s", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
        XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion), x.hasDepthLayer ? "yes" : "no",
        x.hasRefreshRate ? "yes" : "no");

    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XR_CHECK(xrGetSystem(x.instance, &si, &x.systemId));
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    xrGetSystemProperties(x.instance, x.systemId, &sp);
    Log("system: %s (vendor %u), max swapchain %ux%u, orientation tracking %d, position tracking %d", sp.systemName, sp.vendorId,
        sp.graphicsProperties.maxSwapchainImageWidth, sp.graphicsProperties.maxSwapchainImageHeight,
        sp.trackingProperties.orientationTracking, sp.trackingProperties.positionTracking);

    if (!GetProc("xrGetVulkanGraphicsRequirements2KHR", x.getGraphicsRequirements2) ||
        !GetProc("xrCreateVulkanInstanceKHR", x.createVulkanInstance) ||
        !GetProc("xrCreateVulkanDeviceKHR", x.createVulkanDevice) ||
        !GetProc("xrGetVulkanGraphicsDevice2KHR", x.getVulkanGraphicsDevice2))
        return false;

    // must be called before xrCreateVulkanInstanceKHR
    XrGraphicsRequirementsVulkan2KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_CHECK(x.getGraphicsRequirements2(x.instance, x.systemId, &req));
    Log("Vulkan API supported by the runtime: %u.%u to %u.%u", XR_VERSION_MAJOR(req.minApiVersionSupported),
        XR_VERSION_MINOR(req.minApiVersionSupported), XR_VERSION_MAJOR(req.maxApiVersionSupported),
        XR_VERSION_MINOR(req.maxApiVersionSupported));
    return true;
}

void DestroyInstance()
{
    XrState& x = Xr();
    DestroySession();
    if (x.instance != XR_NULL_HANDLE) xrDestroyInstance(x.instance);
    x.instance = XR_NULL_HANDLE;
    x.systemId = XR_NULL_SYSTEM_ID;
}

static bool CreateAppSpace()
{
    XrState& x = Xr();
    uint32_t count = 0;
    xrEnumerateReferenceSpaces(x.session, 0, &count, nullptr);
    std::vector<XrReferenceSpaceType> spaces(count);
    xrEnumerateReferenceSpaces(x.session, count, &count, spaces.data());
    x.appSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    for (auto s : spaces)
        if (s == XR_REFERENCE_SPACE_TYPE_STAGE) x.appSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;

    XrReferenceSpaceCreateInfo ci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    ci.referenceSpaceType = x.appSpaceType;
    ci.poseInReferenceSpace.orientation.w = 1.0f;
    XR_CHECK(xrCreateReferenceSpace(x.session, &ci, &x.appSpace));
    Log("app space: %s", x.appSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? "STAGE" : "LOCAL");
    return true;
}

bool CreateSession(VkInstance vkInstance, VkPhysicalDevice physicalDevice, VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex)
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (x.instance == XR_NULL_HANDLE) return false;
    if (x.session != XR_NULL_HANDLE) return true;
    if (physicalDevice != x.physicalDevice)
        LogWarning("Unity's Vulkan device is not on the GPU the runtime asked for (%p != %p)", (void*)physicalDevice, (void*)x.physicalDevice);

    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = vkInstance;
    binding.physicalDevice = physicalDevice;
    binding.device = device;
    binding.queueFamilyIndex = queueFamilyIndex;
    binding.queueIndex = queueIndex;
    XrSessionCreateInfo ci{XR_TYPE_SESSION_CREATE_INFO};
    ci.next = &binding;
    ci.systemId = x.systemId;
    XR_CHECK(xrCreateSession(x.instance, &ci, &x.session));
    Log("session created (queue family %u, queue %u)", queueFamilyIndex, queueIndex);
    x.state = XR_SESSION_STATE_UNKNOWN;
    return CreateAppSpace();
}

void DestroySession()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (x.session == XR_NULL_HANDLE) return;
    if (x.running) xrEndSession(x.session);
    if (x.appSpace != XR_NULL_HANDLE) xrDestroySpace(x.appSpace);
    xrDestroySession(x.session);
    x.appSpace = XR_NULL_HANDLE;
    x.session = XR_NULL_HANDLE;
    x.running = false;
    x.frameBegun = false;
    x.state = XR_SESSION_STATE_UNKNOWN;
    Log("session destroyed");
}

static void OnStateChanged(XrSessionState state)
{
    XrState& x = Xr();
    Log("session state %s -> %s", StateStr(x.state), StateStr(state));
    x.state = state;
    switch (state)
    {
    case XR_SESSION_STATE_READY:
    {
        XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
        bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        XrResult r = xrBeginSession(x.session, &bi);
        x.running = XR_SUCCEEDED(r);
        if (!x.running) LogError("xrBeginSession failed: %s", ResultStr(r));
        break;
    }
    case XR_SESSION_STATE_STOPPING:
        x.frameBegun = false;
        xrEndSession(x.session);
        x.running = false;
        break;
    case XR_SESSION_STATE_EXITING:
    case XR_SESSION_STATE_LOSS_PENDING:
        x.exitRequested = true; // step 5: recreate the session on LOSS_PENDING instead
        break;
    default:
        break;
    }
}

void PollEvents()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (x.instance == XR_NULL_HANDLE) return;
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(x.instance, &ev) == XR_SUCCESS)
    {
        switch (ev.type)
        {
        case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
        {
            auto* e = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
            if (e->session == x.session) OnStateChanged(e->state);
            break;
        }
        case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
            LogWarning("instance loss pending");
            x.exitRequested = true;
            break;
        case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED:
            Log("interaction profile changed");
            break;
        case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
            Log("reference space change pending");
            break;
        case XR_TYPE_EVENT_DATA_EVENTS_LOST:
            LogWarning("events lost: %u", reinterpret_cast<XrEventDataEventsLost*>(&ev)->lostEventCount);
            break;
        default:
            break;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

bool BeginFrame()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (!x.running) return false;
    if (x.frameBegun)
    {
        // Unity did not submit the previous frame (no render pass): end it before the next xrWaitFrame
        XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
        ei.displayTime = x.frameState.predictedDisplayTime;
        ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        xrEndFrame(x.session, &ei);
        x.frameBegun = false;
    }
    x.frameState = {XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
    XrResult r = xrWaitFrame(x.session, &wi, &x.frameState);
    if (XR_FAILED(r))
    {
        LogError("xrWaitFrame failed: %s", ResultStr(r));
        return false;
    }
    XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
    r = xrBeginFrame(x.session, &bi);
    if (XR_FAILED(r))
    {
        LogError("xrBeginFrame failed: %s", ResultStr(r));
        return false;
    }
    x.frameBegun = true;
    static bool s_logged = false;
    if (!s_logged)
    {
        s_logged = true;
        Log("first frame: predicted display period %.2f ms, shouldRender %d", x.frameState.predictedDisplayPeriod / 1e6,
            x.frameState.shouldRender);
    }
    return true;
}

void EndFrame()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (!x.frameBegun) return;
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = x.frameState.predictedDisplayTime;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = 0; // step 2: the projection layer
    XrResult r = xrEndFrame(x.session, &ei);
    if (XR_FAILED(r)) LogError("xrEndFrame failed: %s", ResultStr(r));
    x.frameBegun = false;
}

bool IsFocused()
{
    return Xr().state == XR_SESSION_STATE_FOCUSED;
}
} // namespace oxrl
