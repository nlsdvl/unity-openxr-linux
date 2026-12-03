using System.Runtime.InteropServices;
using UnityEngine;

namespace OpenXRLinux
{
    // Quits the player once the OpenXR runtime has ended the session (EXITING, LOSS_PENDING) or is gone (server stopped):
    // on a headless server nobody can close the window, and the launcher can then start the player again.
    // Created by OpenXRLinuxLoader.Start in Linux players.
    public class OpenXRLinuxExitWatcher : MonoBehaviour
    {
#if UNITY_STANDALONE_LINUX && !UNITY_EDITOR
        [DllImport(OpenXRLinuxLoader.LibraryName)]
        [return: MarshalAs(UnmanagedType.I1)]
        private static extern bool OpenXRLinux_ExitRequested();
#else
        private static bool OpenXRLinux_ExitRequested() { return false; }
#endif

        private static OpenXRLinuxExitWatcher s_instance;
        private bool m_quitting;

        public static void Ensure()
        {
            if (s_instance != null) return;
            var go = new GameObject("OpenXRLinuxExitWatcher") { hideFlags = HideFlags.HideAndDontSave };
            DontDestroyOnLoad(go);
            s_instance = go.AddComponent<OpenXRLinuxExitWatcher>();
        }

        private void Update()
        {
            if (m_quitting || !OpenXRLinux_ExitRequested()) return;
            m_quitting = true;
            Debug.Log("OXRL the OpenXR session has ended: quitting the player");
            Application.Quit();
        }
    }
}
