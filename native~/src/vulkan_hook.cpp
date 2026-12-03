// Unity's Vulkan instance and device, created through OpenXR (XR_KHR_vulkan_enable2): the runtime adds the extensions it
// needs and decides the GPU. Installed with IUnityGraphicsVulkanV2::AddInterceptInitialization from XRSDKPreInit.

#include "vulkan_hook.h"

#include <cstring>

#include "log.h"
#include "xr.h"

namespace oxrl
{
static PFN_vkGetInstanceProcAddr s_gipa = nullptr; // the Vulkan loader's
static VkInstance s_vkInstance = VK_NULL_HANDLE;

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(VkInstance instance, const char* name);

static void LogDevice(VkInstance instance, VkPhysicalDevice device, const char* what)
{
    auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(s_gipa(instance, "vkGetPhysicalDeviceProperties"));
    if (!props || device == VK_NULL_HANDLE) return;
    VkPhysicalDeviceProperties p{};
    props(device, &p);
    Log("%s: %s (vendor 0x%04x, device 0x%04x, Vulkan %u.%u.%u)", what, p.deviceName, p.vendorID, p.deviceID,
        VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
}

static VKAPI_ATTR VkResult VKAPI_CALL HookCreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* allocator, VkInstance* out)
{
    XrState& x = Xr();
    auto real = reinterpret_cast<PFN_vkCreateInstance>(s_gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (x.instance == XR_NULL_HANDLE) return real(ci, allocator, out);

    uint32_t api = ci->pApplicationInfo ? ci->pApplicationInfo->apiVersion : VK_API_VERSION_1_0;
    Log("vkCreateInstance through OpenXR (Unity asks for Vulkan %u.%u, %u extensions)", VK_API_VERSION_MAJOR(api),
        VK_API_VERSION_MINOR(api), ci->enabledExtensionCount);
    XrVulkanInstanceCreateInfoKHR info{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    info.systemId = x.systemId;
    info.pfnGetInstanceProcAddr = s_gipa;
    info.vulkanCreateInfo = ci;
    info.vulkanAllocator = allocator;
    VkResult vr = VK_SUCCESS;
    XrResult r = x.createVulkanInstance(x.instance, &info, out, &vr);
    if (XR_FAILED(r))
    {
        LogError("xrCreateVulkanInstanceKHR failed: %s", ResultStr(r));
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (vr != VK_SUCCESS)
    {
        LogError("vkCreateInstance (through OpenXR) failed: %d", (int)vr);
        return vr;
    }
    s_vkInstance = *out;

    XrVulkanGraphicsDeviceGetInfoKHR gi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    gi.systemId = x.systemId;
    gi.vulkanInstance = *out;
    r = x.getVulkanGraphicsDevice2(x.instance, &gi, &x.physicalDevice);
    if (XR_FAILED(r))
        LogError("xrGetVulkanGraphicsDevice2KHR failed: %s", ResultStr(r));
    else
        LogDevice(*out, x.physicalDevice, "GPU chosen by the runtime");
    return VK_SUCCESS;
}

// Unity sees only the runtime's GPU, so it cannot create its device on another one.
static VKAPI_ATTR VkResult VKAPI_CALL HookEnumeratePhysicalDevices(VkInstance instance, uint32_t* count, VkPhysicalDevice* devices)
{
    XrState& x = Xr();
    if (x.physicalDevice == VK_NULL_HANDLE)
        return reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(s_gipa(instance, "vkEnumeratePhysicalDevices"))(instance, count, devices);
    if (!devices)
    {
        *count = 1;
        return VK_SUCCESS;
    }
    if (*count < 1) return VK_INCOMPLETE;
    devices[0] = x.physicalDevice;
    *count = 1;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL HookCreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* ci,
                                                       const VkAllocationCallbacks* allocator, VkDevice* out)
{
    XrState& x = Xr();
    if (x.instance == XR_NULL_HANDLE || x.physicalDevice == VK_NULL_HANDLE)
    {
        // the runtime gave no GPU: Unity's own vkCreateDevice
        LogWarning("vkCreateDevice without OpenXR");
        auto real = reinterpret_cast<PFN_vkCreateDevice>(s_gipa(s_vkInstance, "vkCreateDevice"));
        return real ? real(physicalDevice, ci, allocator, out) : VK_ERROR_INITIALIZATION_FAILED;
    }
    if (physicalDevice != x.physicalDevice) LogWarning("Unity creates its device on another GPU than the runtime's");
    Log("vkCreateDevice through OpenXR (%u queue create infos, %u extensions)", ci->queueCreateInfoCount, ci->enabledExtensionCount);
    XrVulkanDeviceCreateInfoKHR info{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    info.systemId = x.systemId;
    info.pfnGetInstanceProcAddr = s_gipa;
    info.vulkanPhysicalDevice = physicalDevice;
    info.vulkanCreateInfo = ci;
    info.vulkanAllocator = allocator;
    VkResult vr = VK_SUCCESS;
    XrResult r = x.createVulkanDevice(x.instance, &info, out, &vr);
    if (XR_FAILED(r))
    {
        LogError("xrCreateVulkanDeviceKHR failed: %s", ResultStr(r));
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (vr != VK_SUCCESS) LogError("vkCreateDevice (through OpenXR) failed: %d", (int)vr);
    return vr;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL HookGetInstanceProcAddr(VkInstance instance, const char* name)
{
    if (!strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(HookGetInstanceProcAddr);
    if (!strcmp(name, "vkCreateInstance")) return reinterpret_cast<PFN_vkVoidFunction>(HookCreateInstance);
    if (!strcmp(name, "vkEnumeratePhysicalDevices")) return reinterpret_cast<PFN_vkVoidFunction>(HookEnumeratePhysicalDevices);
    if (!strcmp(name, "vkCreateDevice")) return reinterpret_cast<PFN_vkVoidFunction>(HookCreateDevice);
    return s_gipa(instance, name);
}

PFN_vkGetInstanceProcAddr UNITY_INTERFACE_API VulkanInitIntercept(PFN_vkGetInstanceProcAddr getInstanceProcAddr, void* userdata)
{
    s_gipa = getInstanceProcAddr;
    if (Xr().instance == XR_NULL_HANDLE)
    {
        Log("vk intercept: no OpenXR instance, Unity creates Vulkan itself");
        return getInstanceProcAddr;
    }
    Log("vk intercept: Unity's Vulkan instance and device go through OpenXR");
    return HookGetInstanceProcAddr;
}
} // namespace oxrl
