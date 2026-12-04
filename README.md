# unity-openxr-linux

A Unity XR provider (display and input) that drives **OpenXR on Linux x86_64 players**, with Vulkan.

Unity's own OpenXR package does not support Linux players. This package fills that gap with a native plugin written on
the Unity XR SDK: it creates the OpenXR instance and session, makes Unity create its Vulkan device through OpenXR
(`XR_KHR_vulkan_enable2`), renders each eye into the runtime's swapchains and exposes the headset and the controllers as
Unity input devices. Scenes, cameras and `UnityEngine.XR` input work as with any other XR plug-in.

It was written to run a Unity app as the OpenXR application of a [Monado](https://monado.freedesktop.org/) based
streaming server ([electric-maple](https://gitlab.freedesktop.org/monado/electric-maple)), headless on a Linux server,
with a Quest 3 as the client.

> **Status: experimental.** Tested with one setup only: Unity 6000.3.23f1, the built-in render pipeline, Ubuntu 26.04,
> an NVIDIA RTX 3070 and electric-maple (Monado) with a Quest 3 client. Other runtimes, GPUs and render pipelines are
> untested.

## Features

- Stereo rendering in **multi-pass** into the runtime's swapchains (sRGB when available), one projection layer per
  frame, at the runtime's frame rate.
- Headset tracking: the HMD input device with its device, center eye, left eye and right eye poses.
- Controllers through OpenXR actions, with bindings for the **Oculus Touch** and **KHR simple** interaction profiles:
  left and right controller devices with device and pointer poses, `primary2DAxis` and its click, `trigger` and
  `grip` (with their button states), and the primary, secondary and menu buttons.
- Floor tracking origin with the `STAGE` space when the runtime has one, `LOCAL` otherwise.
- The app quits by itself when the runtime ends the session or goes away (`EXITING`, `LOSS_PENDING`, lost instance),
  so a launcher script can wait for the runtime and start it again.
- Frame statistics in the player log every 5 s: frames rendered per second against the runtime's rate, frame time and
  the margin before the predicted display time.

## Limitations

- **Linux x86_64 and Vulkan only.** The provider has no OpenGL path.
- **Multi-pass only.** Single-pass instanced rendering exists behind `OXRL_SINGLEPASS=1` but renders a black image with
  the built-in render pipeline.
- No depth layer is submitted, and there are no haptics, no hand tracking and no controller models.
- The OpenXR application name is the executable's name without its extension.
- The settings page (Project Settings > XR Plug-in Management > OpenXR (Linux)) has no options yet.

## Requirements

- Unity 6000.3 with the **Linux Build Support** module (tested with the Mono scripting backend).
- XR Plug-in Management (`com.unity.xr.management` 4.6.1, a dependency of this package).
- A Linux x86_64 machine with a Vulkan GPU, and an OpenXR runtime installed or chosen with `XR_RUNTIME_JSON`.
- An X display for the player, even when all its images go to OpenXR. On a headless server, Xvfb works.

## Installation

Add the package to `Packages/manifest.json`, from its git repository or from a local checkout:

```json
"unity-openxr-linux": "https://github.com/nlsdvl/unity-openxr-linux.git",
"unity-openxr-linux": "file:../../unity-openxr-linux",
```

Then, in the project:

1. **Project Settings > XR Plug-in Management**, Standalone tab: enable **OpenXR (Linux)**.
2. **Project Settings > Player > Linux > Other Settings**: uncheck *Auto Graphics API* and leave **Vulkan** as the
   only graphics API. A Linux build with this loader and another graphics API fails with a message saying so.
3. Build for **Linux** (`StandaloneLinux64`).

The Standalone loader list is shared by Windows, macOS and Linux. If the project also builds for Windows with Unity's
OpenXR plug-in, swap the list from a build script for Linux builds, and restore it afterwards.

After a Linux build, the package copies its `UnitySubsystemsManifest.json` into
`<App>_Data/UnitySubsystems/UnityOpenXRLinux/`. Unity does this by itself only for packages inside the project, and
the player cannot register the provider without it.

## Running

```bash
XR_RUNTIME_JSON=/path/to/openxr_runtime.json ./MyApp.x86_64 -logFile -
```

On a server with no desktop session, start the player on a virtual X screen. A small one is enough, because the
window only shows a mirror of the left eye:

```bash
Xvfb :99 -screen 0 64x64x24 &
DISPLAY=:99 XR_RUNTIME_JSON=/path/to/openxr_runtime.json ./MyApp.x86_64 -screen-fullscreen 1 -logFile -
```

The provider's log lines start with `OXRL`:

```bash
grep -E 'OXRL (session state|frames|interaction profile|input)' Player.log
```

- the session goes `IDLE`, `READY`, `SYNCHRONIZED`, `VISIBLE`, then `FOCUSED`;
- every 5 s, `frames: 72.0/s begun, 72.0/s rendered (runtime period 13.89 ms = 72.0 Hz); frame 1.0 ms avg, ...`;
- the interaction profile of each hand, then each button press and thumbstick push.

Environment variables:

| Variable | Effect |
|---|---|
| `XR_RUNTIME_JSON` | The OpenXR runtime manifest to use (read by the OpenXR loader). |
| `OXRL_SINGLEPASS=1` | Single-pass instanced rendering (experimental, see the limitations). |

Vulkan validation: `VK_LOADER_LAYERS_ENABLE='*validation' ./MyApp.x86_64 ...` (package `vulkan-validationlayers`).

## Building the native library

The built library, `Runtime/Plugins/Linux/x86_64/libUnityOpenXRLinux.so`, is committed, so using the package needs no
build. To rebuild it, you need CMake 3.22 or newer, a C++17 compiler, the Vulkan headers and a static build of the
OpenXR loader from [OpenXR-SDK-Source](https://github.com/KhronosGroup/OpenXR-SDK-Source) (tested with 1.1.65):

```bash
cmake -S OpenXR-SDK-Source -B OpenXR-SDK-Source/build/linux_static -DCMAKE_BUILD_TYPE=Release -DDYNAMIC_LOADER=OFF \
      -DBUILD_TESTS=OFF -DBUILD_API_LAYERS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
cmake --build OpenXR-SDK-Source/build/linux_static --target openxr_loader

native~/build.sh --sdk /path/to/OpenXR-SDK-Source/build/linux_static   # --debug for a debug build
```

Without `--sdk`, the build looks for `OpenXR-SDK-Source/build/linux_static` next to this repository's folder.

The OpenXR loader, libstdc++ and libgcc are linked statically: the library only needs the system's C library and
Vulkan loader. Unity copies only the plugin itself into the player.

## How it works

- `libUnityOpenXRLinux.so` is preloaded by Unity (`isPreloaded` in its `.meta`). Its `UnityPluginLoad` creates the
  OpenXR instance and adds a Vulkan initialization intercept **before** Unity creates its Vulkan device. Unity's
  `vkCreateInstance` and `vkCreateDevice` then go through `xrCreateVulkanInstanceKHR` and `xrCreateVulkanDeviceKHR`,
  on the physical device the runtime chooses.
- The display provider wraps the runtime's swapchain images as Unity render textures, one render pass per eye, and
  submits a projection layer at the end of each frame.
- The input provider exposes the HMD and the controllers. OpenXR actions are synced and located once per frame, at the
  predicted display time.
- `OpenXRLinuxLoader` (C#) creates and starts the display and input subsystems through XR Plug-in Management.

Source layout:

| Path | Content |
|---|---|
| `Runtime/` | The loader, the settings and the exit watcher (C#), the subsystem manifest and the built library. |
| `Editor/` | Loader metadata for XR Plug-in Management and the Linux build checks. |
| `native~/src/` | The native provider: plugin entry points, OpenXR instance, session and frame loop (`xr.cpp`), Vulkan intercept, display and input providers, actions. |
| `native~/third_party/` | OpenXR and Unity headers, with their license notices. |

## License

[MIT](LICENSE.md). The headers in `native~/third_party` keep their own licenses: the OpenXR headers are Apache-2.0
(Khronos Group), and the Unity plugin and XR SDK headers are under the Unity Companion License (see
`native~/third_party/unity/README.md`).
