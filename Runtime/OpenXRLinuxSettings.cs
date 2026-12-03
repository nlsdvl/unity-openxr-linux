using UnityEngine;
using UnityEngine.XR.Management;

namespace OpenXRLinux
{
    // Settings of the provider, shown in Project Settings > XR Plug-in Management > OpenXR (Linux). Empty for now: the
    // stereo mode, depth layer and interaction profile come here in later steps.
    [XRConfigurationData("OpenXR (Linux)", "unity-openxr-linux.settings")]
    public class OpenXRLinuxSettings : ScriptableObject
    {
    }
}
