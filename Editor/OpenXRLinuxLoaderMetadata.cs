using System.Collections.Generic;
using UnityEditor;
using UnityEditor.XR.Management.Metadata;
using UnityEngine;

namespace OpenXRLinux.Editor
{
    // Lists the loader in Project Settings > XR Plug-in Management for Standalone. Windows, macOS and Linux share that list:
    // tools/build-linux.sh (BuildCli.BuildLinux) puts this loader in it for Linux builds only.
    class OpenXRLinuxPackage : IXRPackage
    {
        class LoaderMetadata : IXRLoaderMetadata
        {
            public string loaderName { get; set; }
            public string loaderType { get; set; }
            public List<BuildTargetGroup> supportedBuildTargets { get; set; }
        }

        class PackageMetadata : IXRPackageMetadata
        {
            public string packageName { get; set; }
            public string packageId { get; set; }
            public string settingsType { get; set; }
            public List<IXRLoaderMetadata> loaderMetadata { get; set; }
        }

        static readonly IXRPackageMetadata s_Metadata = new PackageMetadata
        {
            packageName = "OpenXR (Linux)",
            packageId = "unity-openxr-linux",
            settingsType = typeof(OpenXRLinuxSettings).FullName,
            loaderMetadata = new List<IXRLoaderMetadata>
            {
                new LoaderMetadata
                {
                    loaderName = "OpenXR (Linux)",
                    loaderType = typeof(OpenXRLinuxLoader).FullName,
                    supportedBuildTargets = new List<BuildTargetGroup> { BuildTargetGroup.Standalone },
                },
            },
        };

        public IXRPackageMetadata metadata { get { return s_Metadata; } }

        public bool PopulateNewSettingsInstance(ScriptableObject obj) { return obj is OpenXRLinuxSettings; }
    }
}
