#include "xr.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "actions.h"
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
        if (!strcmp(p.extensionName, XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME)) x.hasTimespec = true;
    }
    if (!hasVk2)
    {
        LogError("the runtime has no %s", XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
        return false;
    }
    std::vector<const char*> exts{XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    if (x.hasDepthLayer) exts.push_back(XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME);
    if (x.hasRefreshRate) exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (x.hasTimespec) exts.push_back(XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME);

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

    if (x.hasTimespec && !GetProc("xrConvertTimespecTimeToTimeKHR", x.timespecToTime)) x.hasTimespec = false;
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
    if (!CreateActions()) LogWarning("no controller actions: the controllers will not be available");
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

    ci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_CHECK(xrCreateReferenceSpace(x.session, &ci, &x.viewSpace));
    return true;
}

// VkFormat values, so that this file does not depend on the Vulkan header version
enum : int64_t
{
    kR8G8B8A8_UNORM = 37,
    kR8G8B8A8_SRGB = 43,
    kB8G8R8A8_UNORM = 44,
    kB8G8R8A8_SRGB = 50,
};

static bool CreateSwapchains()
{
    XrState& x = Xr();
    uint32_t count = 0;
    XR_CHECK(xrEnumerateSwapchainFormats(x.session, 0, &count, nullptr));
    std::vector<int64_t> formats(count);
    XR_CHECK(xrEnumerateSwapchainFormats(x.session, count, &count, formats.data()));
    x.colorFormat = 0;
    for (int64_t want : {kR8G8B8A8_SRGB, kB8G8R8A8_SRGB, kR8G8B8A8_UNORM, kB8G8R8A8_UNORM})
    {
        for (int64_t f : formats)
            if (f == want) x.colorFormat = f;
        if (x.colorFormat) break;
    }
    if (!x.colorFormat)
    {
        LogError("the runtime offers none of the RGBA8 / BGRA8 swapchain formats (%u formats)", count);
        return false;
    }

    XrViewConfigurationView vc[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    XR_CHECK(xrEnumerateViewConfigurationViews(x.instance, x.systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, vc));
    if (count != 2)
    {
        LogError("primary stereo has %u views", count);
        return false;
    }
    x.singlePass = SinglePass();
    if (x.singlePass && (vc[0].recommendedImageRectWidth != vc[1].recommendedImageRectWidth ||
                         vc[0].recommendedImageRectHeight != vc[1].recommendedImageRectHeight))
    {
        LogWarning("the eyes have different sizes: multi-pass");
        x.singlePass = false;
    }
    const int swapchainCount = x.singlePass ? 1 : 2;
    for (int i = 0; i < swapchainCount; i++)
    {
        EyeSwapchain& e = x.eyes[i];
        XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT |
                        XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT; // Unity clears the eye textures with vkCmdClearColorImage
        ci.format = x.colorFormat;
        ci.sampleCount = 1;
        ci.width = vc[i].recommendedImageRectWidth;
        ci.height = vc[i].recommendedImageRectHeight;
        ci.faceCount = 1;
        ci.arraySize = x.singlePass ? 2 : 1;
        ci.mipCount = 1;
        XR_CHECK(xrCreateSwapchain(x.session, &ci, &e.handle));
        e.width = ci.width;
        e.height = ci.height;
        uint32_t n = 0;
        XR_CHECK(xrEnumerateSwapchainImages(e.handle, 0, &n, nullptr));
        e.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        XR_CHECK(xrEnumerateSwapchainImages(e.handle, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(e.images.data())));
        e.acquired = false;
    }
    Log("%s: %d swapchain(s), %ux%u per eye (max %ux%u), VkFormat %lld, %zu images", x.singlePass ? "single-pass instanced" : "multi-pass",
        swapchainCount, x.eyes[0].width, x.eyes[0].height,
        vc[0].maxImageRectWidth, vc[0].maxImageRectHeight, (long long)x.colorFormat, x.eyes[0].images.size());
    return true;
}

static void DestroySwapchains()
{
    XrState& x = Xr();
    for (auto& e : x.eyes)
    {
        if (e.handle != XR_NULL_HANDLE) xrDestroySwapchain(e.handle);
        e = EyeSwapchain{};
    }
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
    if (!CreateAppSpace() || !CreateSwapchains()) return false;
    if (!AttachActions()) LogWarning("controller actions not attached: the controllers will not be available");
    return true;
}

void DestroySession()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (x.session == XR_NULL_HANDLE) return;
    if (x.running) xrEndSession(x.session);
    DestroySwapchains();
    DestroyActionSpaces();
    if (x.viewSpace != XR_NULL_HANDLE) xrDestroySpace(x.viewSpace);
    if (x.appSpace != XR_NULL_HANDLE) xrDestroySpace(x.appSpace);
    xrDestroySession(x.session);
    x.viewSpace = XR_NULL_HANDLE;
    x.appSpace = XR_NULL_HANDLE;
    x.frameRendering = false;
    x.headValid = false;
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
        x.frameRendering = false;
        xrEndSession(x.session);
        x.running = false;
        break;
    case XR_SESSION_STATE_EXITING:
    case XR_SESSION_STATE_LOSS_PENDING:
        if (!x.exitRequested) Log("the runtime ends the session (%s): the player quits", StateStr(state));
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
            OnInteractionProfileChanged();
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

// --- frame helpers (called with the mutex held) -----------------------------------------------------------------------------

// --- frame timing (5 s windows) ----------------------------------------------------------------------------------------------

// now in the runtime's clock, 0 when the runtime cannot convert
static XrTime NowXr()
{
    XrState& x = Xr();
    if (!x.hasTimespec) return 0;
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    XrTime t = 0;
    return XR_SUCCEEDED(x.timespecToTime(x.instance, &ts, &t)) ? t : 0;
}

struct FrameStats
{
    XrTime windowStart = 0;
    uint32_t begun = 0, rendered = 0, timed = 0;
    double frameSum = 0, frameMax = 0;            // ms from xrWaitFrame's return to xrEndFrame (app CPU time per frame)
    double marginSum = 0, marginMin = 1e9;        // ms from xrEndFrame to the predicted display time
    XrTime waitReturn = 0;
};
static FrameStats s_stats;

static void StatsFrameBegun(XrTime predicted, bool rendering)
{
    FrameStats& s = s_stats;
    s.waitReturn = NowXr();
    s.begun++;
    if (rendering) s.rendered++;
    if (!s.windowStart) s.windowStart = predicted;
    if (predicted - s.windowStart < 5000000000LL) return;
    const XrFrameState& fs = Xr().frameState;
    double secs = (predicted - s.windowStart) / 1e9;
    if (s.timed)
        Log("frames: %.1f/s begun, %.1f/s rendered (runtime period %.2f ms = %.1f Hz); frame %.1f ms avg, %.1f max; submitted "
            "%.1f ms before display avg, %.1f min",
            s.begun / secs, s.rendered / secs, fs.predictedDisplayPeriod / 1e6, 1e9 / (double)fs.predictedDisplayPeriod,
            s.frameSum / s.timed, s.frameMax, s.marginSum / s.timed, s.marginMin);
    else
        Log("frames: %.1f/s begun, %.1f/s rendered (runtime period %.2f ms = %.1f Hz)", s.begun / secs, s.rendered / secs,
            fs.predictedDisplayPeriod / 1e6, 1e9 / (double)fs.predictedDisplayPeriod);
    XrTime keep = s.waitReturn;
    s = FrameStats{};
    s.windowStart = predicted;
    s.waitReturn = keep;
}

static void StatsFrameEnded(XrTime predicted)
{
    FrameStats& s = s_stats;
    XrTime now = NowXr();
    if (!now || !s.waitReturn) return;
    double frame = (now - s.waitReturn) / 1e6, margin = (predicted - now) / 1e6;
    s.timed++;
    s.frameSum += frame;
    if (frame > s.frameMax) s.frameMax = frame;
    s.marginSum += margin;
    if (margin < s.marginMin) s.marginMin = margin;
}

static bool LocateViews()
{
    XrState& x = Xr();
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    li.displayTime = x.frameState.predictedDisplayTime;
    li.space = x.appSpace;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    XrResult r = xrLocateViews(x.session, &li, &vs, 2, &count, views);
    if (XR_FAILED(r) || count != 2)
    {
        LogError("xrLocateViews failed: %s", ResultStr(r));
        return false;
    }
    const XrViewStateFlags needed = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if ((vs.viewStateFlags & needed) != needed) return false; // no valid pose: do not render this frame

    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    r = xrLocateSpace(x.viewSpace, x.appSpace, x.frameState.predictedDisplayTime, &loc);
    const XrSpaceLocationFlags locNeeded = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (XR_FAILED(r) || (loc.locationFlags & locNeeded) != locNeeded) return false;

    x.views[0] = views[0];
    x.views[1] = views[1];
    x.head = loc.pose;
    x.headValid = true;
    return true;
}

static bool AcquireImages()
{
    XrState& x = Xr();
    if (x.eyes[0].handle == XR_NULL_HANDLE) return false;
    for (auto& e : x.eyes)
    {
        if (e.handle == XR_NULL_HANDLE) continue; // single-pass: one swapchain
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrResult r = xrAcquireSwapchainImage(e.handle, &ai, &e.index);
        if (XR_FAILED(r))
        {
            LogError("xrAcquireSwapchainImage failed: %s", ResultStr(r));
            return false;
        }
        e.acquired = true;
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        r = xrWaitSwapchainImage(e.handle, &wi);
        if (XR_FAILED(r))
        {
            LogError("xrWaitSwapchainImage failed: %s", ResultStr(r));
            return false;
        }
    }
    return true;
}

static void ReleaseImages()
{
    XrState& x = Xr();
    for (auto& e : x.eyes)
    {
        if (!e.acquired) continue;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        XrResult r = xrReleaseSwapchainImage(e.handle, &ri);
        if (XR_FAILED(r)) LogError("xrReleaseSwapchainImage failed: %s", ResultStr(r));
        e.acquired = false;
    }
}

bool BeginFrame()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (!x.running) return false;
    if (x.frameBegun)
    {
        // Unity did not submit the previous frame: end it (no layer) before the next xrWaitFrame
        ReleaseImages();
        XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
        ei.displayTime = x.frameState.predictedDisplayTime;
        ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        xrEndFrame(x.session, &ei);
        x.frameBegun = false;
        x.frameRendering = false;
    }
    x.frameState = {XR_TYPE_FRAME_STATE};
    XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
    XrResult r = xrWaitFrame(x.session, &wi, &x.frameState);
    if (XR_FAILED(r))
    {
        LogError("xrWaitFrame failed: %s", ResultStr(r));
        CheckLost(r, "xrWaitFrame");
        return false;
    }
    XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
    r = xrBeginFrame(x.session, &bi);
    if (XR_FAILED(r))
    {
        LogError("xrBeginFrame failed: %s", ResultStr(r));
        CheckLost(r, "xrBeginFrame");
        return false;
    }
    x.frameBegun = true;
    x.frameCount++;
    static bool s_logged = false;
    if (!s_logged)
    {
        s_logged = true;
        Log("first frame: predicted display period %.2f ms, shouldRender %d", x.frameState.predictedDisplayPeriod / 1e6,
            x.frameState.shouldRender);
    }
    x.frameRendering = x.frameState.shouldRender && LocateViews() && AcquireImages();
    SyncActions(x.frameState.predictedDisplayTime);

    StatsFrameBegun(x.frameState.predictedDisplayTime, x.frameRendering);
    static bool s_loggedRender = false;
    if (x.frameRendering && !s_loggedRender)
    {
        s_loggedRender = true;
        const XrFovf& f = x.views[0].fov;
        Log("first rendered frame %llu: left eye at (%.3f, %.3f, %.3f), fov L%.1f R%.1f U%.1f D%.1f deg, head at (%.3f, %.3f, %.3f)",
            (unsigned long long)x.frameCount, x.views[0].pose.position.x, x.views[0].pose.position.y, x.views[0].pose.position.z,
            f.angleLeft * 57.2958f, f.angleRight * 57.2958f, f.angleUp * 57.2958f, f.angleDown * 57.2958f, x.head.position.x,
            x.head.position.y, x.head.position.z);
    }
    return true;
}

void EndFrame()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (!x.frameBegun) return;
    ReleaseImages();
    XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    const XrCompositionLayerBaseHeader* layers[1] = {reinterpret_cast<XrCompositionLayerBaseHeader*>(&layer)};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = x.frameState.predictedDisplayTime;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (x.frameRendering)
    {
        // the same poses and fields of view as the render passes (PopulateNextFrameDesc)
        for (int i = 0; i < 2; i++)
        {
            pv[i].pose = x.views[i].pose;
            pv[i].fov = x.views[i].fov;
            const EyeSwapchain& e = x.eyes[x.singlePass ? 0 : i];
            pv[i].subImage.swapchain = e.handle;
            pv[i].subImage.imageRect = {{0, 0}, {(int32_t)e.width, (int32_t)e.height}};
            pv[i].subImage.imageArrayIndex = x.singlePass ? i : 0;
        }
        layer.space = x.appSpace;
        layer.viewCount = 2;
        layer.views = pv;
        ei.layerCount = 1;
        ei.layers = layers;
    }
    if (x.frameRendering) StatsFrameEnded(x.frameState.predictedDisplayTime);
    XrResult r = xrEndFrame(x.session, &ei);
    if (XR_FAILED(r))
    {
        LogError("xrEndFrame failed: %s", ResultStr(r));
        CheckLost(r, "xrEndFrame");
    }
    x.frameBegun = false;
    x.frameRendering = false;
}

void CheckLost(XrResult r, const char* call)
{
    if (r != XR_ERROR_SESSION_LOST && r != XR_ERROR_INSTANCE_LOST && r != XR_ERROR_RUNTIME_FAILURE) return;
    XrState& x = Xr();
    if (!x.exitRequested) LogError("%s: %s, the runtime is gone: the player quits", call, ResultStr(r));
    x.exitRequested = true;
    x.running = false; // no more frame calls
    x.frameBegun = false;
    x.frameRendering = false;
}

FrameInfo CurrentFrame()
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    FrameInfo f;
    f.rendering = x.frameRendering;
    f.head = x.head;
    f.frameCount = x.frameCount;
    f.singlePass = x.singlePass;
    for (int i = 0; i < 2; i++)
    {
        const EyeSwapchain& e = x.eyes[x.singlePass ? 0 : i];
        f.views[i] = x.views[i];
        f.width[i] = e.width;
        f.height[i] = e.height;
        f.imageIndex[i] = e.index;
    }
    return f;
}

bool SinglePass()
{
    static const bool s_single = [] {
        const char* v = getenv("OXRL_SINGLEPASS");
        return v && *v && strcmp(v, "0") != 0;
    }();
    return s_single;
}

std::vector<VkImage> EyeImages(int eye)
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    std::vector<VkImage> v;
    for (const auto& img : x.eyes[eye].images) v.push_back(img.image);
    return v;
}

bool ColorFormatIsBGRA()
{
    int64_t f = Xr().colorFormat;
    return f == kB8G8R8A8_SRGB || f == kB8G8R8A8_UNORM;
}

bool ColorFormatIsSRGB()
{
    int64_t f = Xr().colorFormat;
    return f == kR8G8B8A8_SRGB || f == kB8G8R8A8_SRGB;
}

bool LatestHead(XrPosef& head, XrView views[2])
{
    XrState& x = Xr();
    std::lock_guard<std::mutex> lock(x.mutex);
    if (!x.headValid) return false;
    head = x.head;
    views[0] = x.views[0];
    views[1] = x.views[1];
    return true;
}

bool IsFocused()
{
    return Xr().state == XR_SESSION_STATE_FOCUSED;
}
} // namespace oxrl
