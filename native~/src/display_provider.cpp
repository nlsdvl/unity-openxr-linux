// IUnityXRDisplay provider: the OpenXR session, and multi-pass stereo rendering straight into the runtime's swapchain images.
// Each frame (graphics thread): PopulateNextFrameDesc waits for the runtime (xrWaitFrame), locates the views and acquires one
// image per eye, then declares two render passes on the Unity textures that wrap those images; SubmitCurrentFrame releases the
// images and submits a projection layer with the same poses and fields of view.
// Head tracking goes through the input provider (center eye); the eye poses given here are relative to the head.

#include <atomic>
#include <vector>

#include "display_provider.h"

#include "IUnityGraphics.h"
#include "IUnityGraphicsVulkan.h"
#include "IUnityXRDisplay.h"

#include "convert.h"
#include "log.h"
#include "xr.h"

namespace oxrl
{
static IUnityInterfaces* s_interfaces = nullptr;
static IUnityXRDisplayInterface* s_display = nullptr;
static UnitySubsystemHandle s_handle = nullptr;

// Unity textures wrapping the swapchain images, per eye and image index (0 = not created yet).
static std::vector<UnityXRRenderTextureId> s_textures[2];
static std::atomic<UnityXRRenderTextureId> s_mirrorTexture{0}; // left eye texture of the last rendered frame

static constexpr float kCullingSeparation = 0.064f; // eye distance used for the shared culling sphere

static bool CreateTextures()
{
    for (int eye = 0; eye < 2; eye++)
    {
        std::vector<VkImage> images = EyeImages(eye);
        if (images.empty()) return false;
        if (s_textures[eye].size() == images.size()) continue;
        FrameInfo f = CurrentFrame();
        s_textures[eye].assign(images.size(), 0);
        for (size_t i = 0; i < images.size(); i++)
        {
            UnityXRRenderTextureDesc d{};
            d.colorFormat = ColorFormatIsBGRA() ? kUnityXRRenderTextureFormatBGRA32 : kUnityXRRenderTextureFormatRGBA32;
            d.color.nativePtr = reinterpret_cast<void*>(images[i]); // the VkImage of the swapchain image
            d.depthFormat = kUnityXRDepthTextureFormat24bitOrGreater;
            d.depth.nativePtr = reinterpret_cast<void*>(kUnityXRRenderTextureIdDontCare); // Unity allocates the depth buffer
            d.width = f.width[eye];
            d.height = f.height[eye];
            d.textureArrayLength = 0;
            d.flags = kUnityXRRenderTextureFlagsLockedWidthHeight;
            if (ColorFormatIsSRGB()) d.flags |= kUnityXRRenderTextureFlagsSRGB;
            UnityXRRenderTextureId id = 0;
            UnitySubsystemErrorCode err = s_display->CreateTexture(s_handle, &d, &id);
            if (err != kUnitySubsystemErrorCodeSuccess)
            {
                LogError("CreateTexture eye %d image %zu failed: %d", eye, i, (int)err);
                s_textures[eye].clear();
                return false;
            }
            s_textures[eye][i] = id;
        }
        Log("Unity textures for eye %d: %zu (%ux%u)", eye, images.size(), f.width[eye], f.height[eye]);
    }
    return true;
}

static void DestroyTextures()
{
    s_mirrorTexture = 0;
    for (auto& eye : s_textures)
    {
        for (UnityXRRenderTextureId id : eye)
            if (id) s_display->DestroyTexture(s_handle, id);
        eye.clear();
    }
}

// --- graphics thread -------------------------------------------------------------------------------------------------------

static UnitySubsystemErrorCode UNITY_INTERFACE_API GfxStart(UnitySubsystemHandle handle, void* userData, UnityXRRenderingCapabilities* caps)
{
    caps->noSinglePassRenderingSupport = true; // multi-pass first (step 2)
    caps->invalidateRenderStateAfterEachCallback = false;
    caps->skipPresentToMainScreen = false;
    Log("display graphics thread Start");
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API GfxSubmitCurrentFrame(UnitySubsystemHandle handle, void* userData)
{
    EndFrame();
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API GfxPopulateNextFrameDesc(UnitySubsystemHandle handle, void* userData,
                                                                            const UnityXRFrameSetupHints* hints, UnityXRNextFrameDesc* next)
{
    PollEvents();
    BeginFrame();
    next->renderPassesCount = 0;
    FrameInfo f = CurrentFrame();
    if (!f.rendering || !CreateTextures()) return kUnitySubsystemErrorCodeSuccess; // nothing to render this frame

    // eye poses relative to the head: Unity places the camera with the head pose from the input provider
    XrPosef headInv = PoseInverse(f.head);
    for (int eye = 0; eye < 2; eye++)
    {
        auto& pass = next->renderPasses[eye];
        pass.textureId = s_textures[eye][f.imageIndex[eye]];
        pass.renderParamsCount = 1;
        auto& rp = pass.renderParams[0];
        rp.deviceAnchorToEyePose = ToUnity(PoseMul(headInv, f.views[eye].pose));
        rp.projection = ToUnityProjection(f.views[eye].fov);
        rp.textureArraySlice = 0;
        rp.viewportRect = {0.0f, 0.0f, 1.0f, 1.0f};
        pass.cullingPassIndex = eye;
        auto& cp = next->cullingPasses[eye];
        cp.deviceAnchorToCullingPose = rp.deviceAnchorToEyePose;
        cp.projection = rp.projection;
        cp.separation = kCullingSeparation;
    }
    next->renderPassesCount = 2;
    s_mirrorTexture = next->renderPasses[0].textureId;

    static int s_logged = 0;
    if (s_logged < 1)
    {
        s_logged++;
        const auto& l = next->renderPasses[0].renderParams[0];
        const auto& r = next->renderPasses[1].renderParams[0];
        Log("render passes: left eye at (%.4f, %.4f, %.4f) from the head, right eye at (%.4f, %.4f, %.4f); left half angles "
            "L%.3f R%.3f T%.3f B%.3f; textures %u/%u",
            l.deviceAnchorToEyePose.position.x, l.deviceAnchorToEyePose.position.y, l.deviceAnchorToEyePose.position.z,
            r.deviceAnchorToEyePose.position.x, r.deviceAnchorToEyePose.position.y, r.deviceAnchorToEyePose.position.z,
            l.projection.data.halfAngles.left, l.projection.data.halfAngles.right, l.projection.data.halfAngles.top,
            l.projection.data.halfAngles.bottom, next->renderPasses[0].textureId, next->renderPasses[1].textureId);
    }
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API GfxStop(UnitySubsystemHandle handle, void* userData)
{
    Log("display graphics thread Stop");
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API GfxBlitToMirrorView(UnitySubsystemHandle handle, void* userData, const UnityXRMirrorViewBlitInfo info)
{
    return kUnitySubsystemErrorCodeSuccess;
}

// --- main thread -----------------------------------------------------------------------------------------------------------

static UnitySubsystemErrorCode UNITY_INTERFACE_API UpdateDisplayState(UnitySubsystemHandle handle, void* userData, UnityXRDisplayState* state)
{
    static bool s_focused = false;
    bool focused = IsFocused();
    if (focused != s_focused)
    {
        s_focused = focused;
        Log("display %s", focused ? "focused" : "not focused");
    }
    state->focusLost = !focused;
    state->displayIsTransparent = false;
    state->contentProtectionEnabled = false;
    state->reprojectionMode = kUnityXRReprojectionModePositionAndOrientation;
    state->nativePtr = nullptr;
    return kUnitySubsystemErrorCodeSuccess;
}

// The player window shows the left eye (on the server the window is a 64x64 Xvfb screen, see tools/run-linux.sh).
static UnitySubsystemErrorCode UNITY_INTERFACE_API QueryMirrorViewBlitDesc(UnitySubsystemHandle handle, void* userData,
                                                                           const UnityXRMirrorViewBlitInfo info, UnityXRMirrorViewBlitDesc* desc)
{
    UnityXRRenderTextureId tex = s_mirrorTexture;
    if (!tex || info.mirrorBlitMode == kUnityXRMirrorBlitNone) return kUnitySubsystemErrorCodeFailure;
    desc->nativeBlitAvailable = false;
    desc->nativeBlitInvalidStates = false;
    desc->blitParamsCount = 1;
    desc->blitParams[0].srcTexId = tex;
    desc->blitParams[0].srcTexArraySlice = 0;
    desc->blitParams[0].srcRect = {0.0f, 0.0f, 1.0f, 1.0f};
    desc->blitParams[0].destRect = {0.0f, 0.0f, 1.0f, 1.0f};
    return kUnitySubsystemErrorCodeSuccess;
}

// --- lifecycle -------------------------------------------------------------------------------------------------------------

static UnitySubsystemErrorCode UNITY_INTERFACE_API Initialize(UnitySubsystemHandle handle, void* data)
{
    Log("display Initialize");
    s_handle = handle;
    if (Xr().instance == XR_NULL_HANDLE)
    {
        LogError("display: no OpenXR instance (see the XRSDKPreInit lines above)");
        return kUnitySubsystemErrorCodeFailure;
    }
    UnityXRDisplayGraphicsThreadProvider gfx{};
    gfx.userData = nullptr;
    gfx.Start = GfxStart;
    gfx.SubmitCurrentFrame = GfxSubmitCurrentFrame;
    gfx.PopulateNextFrameDesc = GfxPopulateNextFrameDesc;
    gfx.Stop = GfxStop;
    gfx.BlitToMirrorViewRenderTarget = GfxBlitToMirrorView;
    s_display->RegisterProviderForGraphicsThread(handle, &gfx);

    UnityXRDisplayProvider provider{};
    provider.userData = nullptr;
    provider.UpdateDisplayState = UpdateDisplayState;
    provider.QueryMirrorViewBlitDesc = QueryMirrorViewBlitDesc;
    s_display->RegisterProvider(handle, &provider);
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API Start(UnitySubsystemHandle handle, void* data)
{
    Log("display Start");
    auto* vk = s_interfaces->Get<IUnityGraphicsVulkanV2>();
    if (!vk)
    {
        LogError("display: Unity is not rendering with Vulkan (Player Settings > Linux > Graphics APIs)");
        return kUnitySubsystemErrorCodeFailure;
    }
    UnityVulkanInstance u = vk->Instance();
    if (!CreateSession(u.instance, u.physicalDevice, u.device, u.queueFamilyIndex, 0)) return kUnitySubsystemErrorCodeFailure;
    return kUnitySubsystemErrorCodeSuccess;
}

static void UNITY_INTERFACE_API Stop(UnitySubsystemHandle handle, void* data)
{
    Log("display Stop");
    DestroyTextures(); // before the swapchains they wrap
    DestroySession();
}

static void UNITY_INTERFACE_API Shutdown(UnitySubsystemHandle handle, void* data)
{
    Log("display Shutdown");
}

bool RegisterDisplayLifecycle(IUnityInterfaces* interfaces, const char* pluginName, const char* id)
{
    s_interfaces = interfaces;
    s_display = interfaces->Get<IUnityXRDisplayInterface>();
    if (!s_display)
    {
        LogError("no IUnityXRDisplayInterface");
        return false;
    }
    static UnityLifecycleProvider lifecycle{};
    lifecycle.userData = nullptr;
    lifecycle.Initialize = Initialize;
    lifecycle.Start = Start;
    lifecycle.Stop = Stop;
    lifecycle.Shutdown = Shutdown;
    UnitySubsystemErrorCode err = s_display->RegisterLifecycleProvider(pluginName, id, &lifecycle);
    // kUnitySubsystemErrorCodeFailure is expected from UnityPluginLoad of a preloaded library: the subsystem manifests are read later,
    // and Unity still calls Initialize (see plugin.cpp)
    Log("display lifecycle provider %s: %d (1 is expected before the subsystem manifests are read)", id, (int)err);
    return err == kUnitySubsystemErrorCodeSuccess || err == kUnitySubsystemErrorCodeFailure;
}
} // namespace oxrl
