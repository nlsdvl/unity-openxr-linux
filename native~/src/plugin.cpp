// Entry points of libUnityOpenXRLinux.so, the Unity XR provider that drives OpenXR (Monado) with Vulkan on Linux players.
//
// Order at start, as seen in Player.log with Unity 6000.3 (step 1):
//   1. UnityPluginLoad, first, because the library is preloaded (Plugins/.../libUnityOpenXRLinux.so.meta: isPreloaded). It creates the
//      OpenXR instance, adds the Vulkan initialization intercept and registers the display and input lifecycle providers.
//      The registrations return kUnitySubsystemErrorCodeFailure, because the player reads UnitySubsystems/*/UnitySubsystemsManifest.json
//      only later, but Unity keeps them and calls Initialize once the manifest is read.
//   2. The intercept runs once, at Unity's Vulkan detection: from then on Unity's vkCreateInstance / vkCreateDevice go through
//      OpenXR (XR_KHR_vulkan_enable2).
//   3. XRSDKPreInit (OpenXRLinuxLoader implements IXRLoaderPreInit): registers the pre-init provider; the instance and the
//      intercept already exist. Then Unity creates its real VkInstance and VkDevice, through the intercept.
//   4. OpenXRLinuxLoader.Initialize / Start (C#) create and start the subsystems: lifecycle Initialize / Start.

#include <cstring>

#include "IUnityGraphics.h"
#include "IUnityGraphicsVulkan.h"
#include "IUnityInterface.h"
#include "IUnityXRDisplay.h"
#include "IUnityXRInput.h"
#include "IUnityXRPreInit.h"
#include "UnitySubsystemTypes.h"

#include "display_provider.h"
#include "log.h"
#include "vulkan_hook.h"
#include "xr.h"

namespace
{
const char* kPluginName = "UnityOpenXRLinux";
const char* kDisplayId = "OpenXRLinux-Display";
const char* kInputId = "OpenXRLinux-Input";

IUnityInterfaces* s_interfaces = nullptr;
bool s_interceptAdded = false;

// --- Vulkan initialization intercept -------------------------------------------------------------------------------------

void AddVulkanIntercept(const char* where)
{
    if (s_interceptAdded || !s_interfaces) return;
    if (auto* vk2 = s_interfaces->Get<IUnityGraphicsVulkanV2>())
    {
        s_interceptAdded = vk2->AddInterceptInitialization(oxrl::VulkanInitIntercept, nullptr, kUnityVulkanInitCallbackMaxPriority);
        oxrl::Log("AddInterceptInitialization from %s: %s", where, s_interceptAdded ? "ok" : "refused (too late?)");
    }
    else if (auto* vk = s_interfaces->Get<IUnityGraphicsVulkan>())
    {
        s_interceptAdded = vk->InterceptInitialization(oxrl::VulkanInitIntercept, nullptr);
        oxrl::Log("InterceptInitialization (V1) from %s: %s", where, s_interceptAdded ? "ok" : "refused (too late?)");
    }
    else
    {
        oxrl::LogWarning("no IUnityGraphicsVulkan interface from %s (graphics API is not Vulkan?)", where);
    }
}

// --- Pre-init provider -----------------------------------------------------------------------------------------------------

bool UNITY_INTERFACE_API GetPreInitFlags(void* userData, uint64_t* flags)
{
    *flags = 0;
    static bool s_logged = false; // Unity asks every frame
    if (!s_logged) oxrl::Log("pre-init GetPreInitFlags");
    s_logged = true;
    return true;
}

bool UNITY_INTERFACE_API GetGraphicsAdapterId(void* userData, UnityXRPreInitRenderer renderer, uint64_t rendererData, uint64_t* adapterId)
{
    oxrl::Log("pre-init GetGraphicsAdapterId renderer=%d", (int)renderer);
    return false; // step 1.4: the physical device from xrGetVulkanGraphicsDevice2KHR
}

bool UNITY_INTERFACE_API GetVulkanInstanceExtensions(void* userData, uint32_t capacity, uint32_t* countOut, char* names)
{
    oxrl::Log("pre-init GetVulkanInstanceExtensions capacity=%u", capacity);
    *countOut = 0;
    return false;
}

bool UNITY_INTERFACE_API GetVulkanDeviceExtensions(void* userData, uint32_t capacity, uint32_t* countOut, char* names)
{
    oxrl::Log("pre-init GetVulkanDeviceExtensions capacity=%u", capacity);
    *countOut = 0;
    return false;
}

// --- Input lifecycle provider (step 3: devices and actions) ----------------------------------------------------------------

UnitySubsystemErrorCode UNITY_INTERFACE_API InputInitialize(UnitySubsystemHandle handle, void* data)
{
    oxrl::Log("input Initialize");
    return kUnitySubsystemErrorCodeSuccess;
}
UnitySubsystemErrorCode UNITY_INTERFACE_API InputStart(UnitySubsystemHandle handle, void* data)
{
    oxrl::Log("input Start");
    return kUnitySubsystemErrorCodeSuccess;
}
void UNITY_INTERFACE_API InputStop(UnitySubsystemHandle handle, void* data) { oxrl::Log("input Stop"); }
void UNITY_INTERFACE_API InputShutdown(UnitySubsystemHandle handle, void* data) { oxrl::Log("input Shutdown"); }

} // namespace

extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API XRSDKPreInit(IUnityInterfaces* interfaces)
{
    s_interfaces = interfaces;
    oxrl::LogInit(interfaces);
    oxrl::Log("XRSDKPreInit");
    // normally created in UnityPluginLoad already; CreateInstance does nothing then
    if (oxrl::Xr().instance == XR_NULL_HANDLE && !oxrl::CreateInstance())
        oxrl::LogError("no OpenXR instance: the player runs without XR");

    if (auto* preInit = interfaces->Get<IUnityXRPreInit>())
    {
        static UnityXRPreInitProvider provider{};
        provider.userData = nullptr;
        provider.GetPreInitFlags = GetPreInitFlags;
        provider.GetGraphicsAdapterId = GetGraphicsAdapterId;
        provider.GetVulkanInstanceExtensions = GetVulkanInstanceExtensions;
        provider.GetVulkanDeviceExtensions = GetVulkanDeviceExtensions;
        preInit->RegisterPreInitProvider(&provider);
        oxrl::Log("pre-init provider registered");
    }
    else
    {
        oxrl::LogError("no IUnityXRPreInit interface");
    }
    AddVulkanIntercept("XRSDKPreInit");
}

extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API UnityPluginLoad(IUnityInterfaces* interfaces)
{
    s_interfaces = interfaces;
    oxrl::LogInit(interfaces);
    oxrl::Log("UnityPluginLoad");
    // runs before XRSDKPreInit and before Unity's Vulkan detection: the OpenXR instance must exist before the intercept is used
    if (oxrl::Xr().instance == XR_NULL_HANDLE && !oxrl::CreateInstance())
        oxrl::LogError("no OpenXR instance: the player runs without XR");
    AddVulkanIntercept("UnityPluginLoad");

    oxrl::RegisterDisplayLifecycle(interfaces, kPluginName, kDisplayId);

    if (auto* input = interfaces->Get<IUnityXRInputInterface>())
    {
        static UnityLifecycleProvider lifecycle{};
        lifecycle.userData = nullptr;
        lifecycle.Initialize = InputInitialize;
        lifecycle.Start = InputStart;
        lifecycle.Stop = InputStop;
        lifecycle.Shutdown = InputShutdown;
        UnitySubsystemErrorCode err = input->RegisterLifecycleProvider(kPluginName, kInputId, &lifecycle);
        oxrl::Log("input lifecycle provider %s: %d (1 is expected before the subsystem manifests are read)", kInputId, (int)err);
    }
    else
    {
        oxrl::LogError("no IUnityXRInputInterface");
    }
}

extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API UnityPluginUnload()
{
    oxrl::Log("UnityPluginUnload");
    oxrl::DestroyInstance();
}
