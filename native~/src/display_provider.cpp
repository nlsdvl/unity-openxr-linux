// IUnityXRDisplay provider: the OpenXR session, and stereo rendering straight into the runtime's swapchain images, multi-pass
// (one swapchain per eye; default) or single-pass instanced (one swapchain with 2 array layers; OXRL_SINGLEPASS=1).
// Single-pass instanced is EXPERIMENTAL: with the built-in render pipeline on Linux Vulkan, Unity wraps the array images and the
// Vulkan validation layer is clean, but most of the scene is not drawn (no camera clear, only an untextured shape) and the
// headset shows black. Not yet understood (2026-12-03); a RenderDoc capture of a single-pass frame is the next step.
// Each frame (graphics thread): PopulateNextFrameDesc waits for the runtime (xrWaitFrame), locates the views and acquires one
// image per eye, then declares two render passes on the Unity textures that wrap those images; SubmitCurrentFrame releases the
// images and submits a projection layer with the same poses and fields of view.
// Head tracking goes through the input provider (center eye); the eye poses given here are relative to the head.

#include <atomic>
#include <cmath>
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

// Unity textures wrapping the swapchain images, per swapchain and image index (single-pass: [0] only, 2-layer arrays).
static std::vector<UnityXRRenderTextureId> s_textures[2];
static std::atomic<UnityXRRenderTextureId> s_mirrorTexture{0}; // left eye texture of the last rendered frame

static constexpr float kCullingSeparation = 0.064f; // eye distance used for the shared culling sphere

static bool CreateTextures()
{
    const int count = SinglePass() ? 1 : 2;
    for (int eye = 0; eye < count; eye++)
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
            d.textureArrayLength = f.singlePass ? 2 : 0; // single-pass: slice 0 left, 1 right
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
        Log("Unity textures for swapchain %d: %zu (%ux%u%s)", eye, images.size(), f.width[eye], f.height[eye], f.singlePass ? ", 2 layers" : "");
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
    caps->noSinglePassRenderingSupport = !SinglePass();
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
    UnityXRPose eyePose[2];
    UnityXRProjection eyeProj[2];
    for (int eye = 0; eye < 2; eye++)
    {
        eyePose[eye] = ToUnity(PoseMul(headInv, f.views[eye].pose));
        eyeProj[eye] = ToUnityProjection(f.views[eye].fov);
    }

    if (f.singlePass)
    {
        // one pass on the 2-layer texture, one render param per eye (instanced), one culling pass covering both eyes
        auto& pass = next->renderPasses[0];
        pass.textureId = s_textures[0][f.imageIndex[0]];
        pass.renderParamsCount = 2;
        for (int eye = 0; eye < 2; eye++)
        {
            auto& rp = pass.renderParams[eye];
            rp.deviceAnchorToEyePose = eyePose[eye];
            rp.projection = eyeProj[eye];
            rp.textureArraySlice = eye;
            rp.viewportRect = {0.0f, 0.0f, 1.0f, 1.0f};
        }
        pass.cullingPassIndex = 0;
        auto& cp = next->cullingPasses[0];
        cp.deviceAnchorToCullingPose = eyePose[0];
        cp.deviceAnchorToCullingPose.position = {(eyePose[0].position.x + eyePose[1].position.x) * 0.5f,
                                                 (eyePose[0].position.y + eyePose[1].position.y) * 0.5f,
                                                 (eyePose[0].position.z + eyePose[1].position.z) * 0.5f};
        cp.projection = eyeProj[0];
        const auto& l = eyeProj[0].data.halfAngles;
        const auto& r = eyeProj[1].data.halfAngles;
        cp.projection.data.halfAngles = {l.left < r.left ? l.left : r.left, l.right > r.right ? l.right : r.right,
                                         l.top > r.top ? l.top : r.top, l.bottom < r.bottom ? l.bottom : r.bottom};
        float dx = eyePose[1].position.x - eyePose[0].position.x, dy = eyePose[1].position.y - eyePose[0].position.y,
              dz = eyePose[1].position.z - eyePose[0].position.z;
        float sep = std::sqrt(dx * dx + dy * dy + dz * dz);
        cp.separation = sep > 0.0f ? sep : kCullingSeparation;
        next->renderPassesCount = 1;
    }
    else
    {
        for (int eye = 0; eye < 2; eye++)
        {
            auto& pass = next->renderPasses[eye];
            pass.textureId = s_textures[eye][f.imageIndex[eye]];
            pass.renderParamsCount = 1;
            auto& rp = pass.renderParams[0];
            rp.deviceAnchorToEyePose = eyePose[eye];
            rp.projection = eyeProj[eye];
            rp.textureArraySlice = 0;
            rp.viewportRect = {0.0f, 0.0f, 1.0f, 1.0f};
            pass.cullingPassIndex = eye;
            auto& cp = next->cullingPasses[eye];
            cp.deviceAnchorToCullingPose = rp.deviceAnchorToEyePose;
            cp.projection = rp.projection;
            cp.separation = kCullingSeparation;
        }
        next->renderPassesCount = 2;
    }
    s_mirrorTexture = next->renderPasses[0].textureId; // slice 0 (left eye) in both modes

    // diagnostics: does Unity render into the swapchain image, or into a texture of its own?
    static int s_checked = 0;
    if (s_checked < 6 && f.frameCount > 30)
    {
        s_checked++;
        UnityXRRenderTextureId id = next->renderPasses[0].textureId;
        VkImage expected = EyeImages(0)[f.imageIndex[0]];
        UnityXRRenderTextureDesc q{};
        UnitySubsystemErrorCode err = s_display->QueryTextureDesc(s_handle, id, &q);
        Log("texture %u: QueryTextureDesc %d, swapchain VkImage %p, Unity color %p (%s), %ux%u, array %u", id, (int)err, (void*)expected,
            q.color.nativePtr, q.color.nativePtr == (void*)expected ? "wrapped" : "NOT the swapchain image", q.width, q.height,
            q.textureArrayLength);
    }

    static int s_logged = 0;
    if (s_logged < 1)
    {
        s_logged++;
        const auto& l = next->renderPasses[0].renderParams[0];
        const auto& r = f.singlePass ? next->renderPasses[0].renderParams[1] : next->renderPasses[1].renderParams[0];
        Log("render passes: left eye at (%.4f, %.4f, %.4f) from the head, right eye at (%.4f, %.4f, %.4f); left half angles "
            "L%.3f R%.3f T%.3f B%.3f; textures %u/%u",
            l.deviceAnchorToEyePose.position.x, l.deviceAnchorToEyePose.position.y, l.deviceAnchorToEyePose.position.z,
            r.deviceAnchorToEyePose.position.x, r.deviceAnchorToEyePose.position.y, r.deviceAnchorToEyePose.position.z,
            l.projection.data.halfAngles.left, l.projection.data.halfAngles.right, l.projection.data.halfAngles.top,
            l.projection.data.halfAngles.bottom, next->renderPasses[0].textureId,
            f.singlePass ? next->renderPasses[0].textureId : next->renderPasses[1].textureId);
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
