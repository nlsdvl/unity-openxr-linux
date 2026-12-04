using System.Collections.Generic;
using UnityEngine;
using UnityEngine.XR;
using UnityEngine.XR.Management;
#if UNITY_EDITOR
using UnityEditor;
#endif

namespace OpenXRLinux
{
    // XR Plug-in Management loader for the native provider libOpenXRLinux.so (ids in UnitySubsystemsManifest.json).
    // IXRLoaderPreInit makes the engine load the library before it creates its Vulkan device: the library's XRSDKPreInit
    // then creates the OpenXR instance and decides the GPU and the Vulkan objects.
    public class OpenXRLinuxLoader : XRLoaderHelper
#if UNITY_EDITOR
        , IXRLoaderPreInit
#endif
    {
        // The name must not contain "UnityOpenXR": Unity's OpenXR package (com.unity.xr.openxr), when it is in the project,
        // leaves every plugin whose path contains "UnityOpenXR" out of builds where its own loader is not active.
        public const string LibraryName = "OpenXRLinux";
        public const string DisplayId = "OpenXRLinux-Display";
        public const string InputId = "OpenXRLinux-Input";

        private static readonly List<XRDisplaySubsystemDescriptor> s_DisplayDescriptors = new List<XRDisplaySubsystemDescriptor>();
        private static readonly List<XRInputSubsystemDescriptor> s_InputDescriptors = new List<XRInputSubsystemDescriptor>();

        public XRDisplaySubsystem displaySubsystem { get { return GetLoadedSubsystem<XRDisplaySubsystem>(); } }
        public XRInputSubsystem inputSubsystem { get { return GetLoadedSubsystem<XRInputSubsystem>(); } }

        public override bool Initialize()
        {
            CreateSubsystem<XRDisplaySubsystemDescriptor, XRDisplaySubsystem>(s_DisplayDescriptors, DisplayId);
            CreateSubsystem<XRInputSubsystemDescriptor, XRInputSubsystem>(s_InputDescriptors, InputId);
            bool ok = displaySubsystem != null && inputSubsystem != null;
            Debug.Log("OXRL loader Initialize: display=" + (displaySubsystem != null) + " input=" + (inputSubsystem != null));
            if (!ok) Deinitialize();
            return ok;
        }

        public override bool Start()
        {
            StartSubsystem<XRDisplaySubsystem>();
            StartSubsystem<XRInputSubsystem>();
            Debug.Log("OXRL loader Start");
            if (Application.isPlaying) OpenXRLinuxExitWatcher.Ensure();
            return true;
        }

        public override bool Stop()
        {
            StopSubsystem<XRInputSubsystem>();
            StopSubsystem<XRDisplaySubsystem>();
            return true;
        }

        public override bool Deinitialize()
        {
            DestroySubsystem<XRInputSubsystem>();
            DestroySubsystem<XRDisplaySubsystem>();
            return base.Deinitialize();
        }

#if UNITY_EDITOR
        public string GetPreInitLibraryName(BuildTarget buildTarget, BuildTargetGroup buildTargetGroup)
        {
            return buildTarget == BuildTarget.StandaloneLinux64 ? LibraryName : null;
        }
#endif
    }
}
