using System.IO;
using System.Linq;
using UnityEditor;
using UnityEditor.Build;
using UnityEditor.Build.Reporting;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEngine.XR.Management;

namespace OpenXRLinux.Editor
{
    // Before a Linux build with this loader active: the player must render with Vulkan only, because the provider creates Unity's
    // Vulkan device through OpenXR (XR_KHR_vulkan_enable2) and has no OpenGL path.
    // After a Linux build: copies Runtime/UnitySubsystemsManifest.json to <player>_Data/UnitySubsystems/UnityOpenXRLinux/. Unity copies the
    // manifests it finds under Assets/ and Library/PackageCache/ only, so a local package (file: outside the project) is missed;
    // without the manifest the player cannot register the display and input subsystems of libUnityOpenXRLinux.so.
    class OpenXRLinuxBuildProcessor : IPreprocessBuildWithReport, IPostprocessBuildWithReport
    {
        const string LibraryName = "UnityOpenXRLinux";

        public int callbackOrder { get { return 0; } }

        public void OnPreprocessBuild(BuildReport report)
        {
            if (report.summary.platform != BuildTarget.StandaloneLinux64) return;
            var perTarget = UnityEditor.XR.Management.XRGeneralSettingsPerBuildTarget.XRGeneralSettingsForBuildTarget(BuildTargetGroup.Standalone);
            var manager = perTarget != null ? perTarget.Manager : null;
            if (manager == null || !manager.activeLoaders.Any(l => l is OpenXRLinuxLoader)) return;
            var apis = PlayerSettings.GetGraphicsAPIs(BuildTarget.StandaloneLinux64);
            if (PlayerSettings.GetUseDefaultGraphicsAPIs(BuildTarget.StandaloneLinux64) || apis.Length != 1 || apis[0] != GraphicsDeviceType.Vulkan)
                throw new BuildFailedException("OpenXR (Linux): set Player Settings > Linux > Graphics APIs to Vulkan only");
        }

        public void OnPostprocessBuild(BuildReport report)
        {
            if (report.summary.platform != BuildTarget.StandaloneLinux64) return;
            var package = UnityEditor.PackageManager.PackageInfo.FindForAssembly(typeof(OpenXRLinuxLoader).Assembly);
            if (package == null)
            {
                Debug.LogWarning("OpenXR (Linux): package not found, UnitySubsystemsManifest.json not copied");
                return;
            }
            string source = Path.Combine(package.resolvedPath, "Runtime", "UnitySubsystemsManifest.json");
            string exe = report.summary.outputPath;
            string dataDir = Path.Combine(Path.GetDirectoryName(exe), Path.GetFileNameWithoutExtension(exe) + "_Data");
            string destDir = Path.Combine(dataDir, "UnitySubsystems", LibraryName);
            if (!File.Exists(source) || !Directory.Exists(dataDir))
                throw new BuildFailedException("OpenXR (Linux): cannot copy " + source + " to " + destDir);
            Directory.CreateDirectory(destDir);
            File.Copy(source, Path.Combine(destDir, "UnitySubsystemsManifest.json"), true);
            Debug.Log("OpenXR (Linux): UnitySubsystemsManifest.json copied to " + destDir);
        }
    }
}
