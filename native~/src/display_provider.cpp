// IUnityXRDisplay provider. Step 1: the session and an OpenXR frame loop with no layer, so the runtime takes the session to
// FOCUSED; no render pass is declared, so Unity renders no XR view yet (step 2: swapchains and the projection layer).

#include "display_provider.h"

#include "IUnityGraphics.h"
#include "IUnityGraphicsVulkan.h"
#include "IUnityXRDisplay.h"

#include "log.h"
#include "xr.h"

namespace oxrl
{
static IUnityInterfaces* s_interfaces = nullptr;
static IUnityXRDisplayInterface* s_display = nullptr;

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

static UnitySubsystemErrorCode UNITY_INTERFACE_API QueryMirrorViewBlitDesc(UnitySubsystemHandle handle, void* userData,
                                                                           const UnityXRMirrorViewBlitInfo info, UnityXRMirrorViewBlitDesc* desc)
{
    return kUnitySubsystemErrorCodeFailure; // no mirror view yet (step 2)
}

// --- lifecycle -------------------------------------------------------------------------------------------------------------

static UnitySubsystemErrorCode UNITY_INTERFACE_API Initialize(UnitySubsystemHandle handle, void* data)
{
    Log("display Initialize");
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
