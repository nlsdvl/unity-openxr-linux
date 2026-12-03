// IUnityXRInput provider. Step 2: the head-mounted display, so that Unity's camera follows the head (TrackedPoseDriver on the
// center eye). The pose is the VIEW space in the app space at the predicted display time of the current frame, located by
// the display provider in BeginFrame, so the camera and the projection layer use the same head pose.
// Step 3 adds the controllers (OpenXR actions).

#include "input_provider.h"

#include "IUnityXRInput.h"

#include "convert.h"
#include "log.h"
#include "xr.h"

namespace oxrl
{
static IUnityXRInputInterface* s_input = nullptr;

static constexpr UnityXRInternalInputDeviceId kHmdId = 1;

// features of the HMD, in the order of FillDeviceDefinition
enum HmdFeature : UnityXRInputFeatureIndex
{
    kIsTracked,
    kTrackingState,
    kDevicePosition,
    kDeviceRotation,
    kCenterEyePosition,
    kCenterEyeRotation,
    kLeftEyePosition,
    kLeftEyeRotation,
    kRightEyePosition,
    kRightEyeRotation,
};

static UnityXRInputTrackingOriginModeFlags s_originMode = kUnityXRInputTrackingOriginModeFloor;

static UnityXRInputTrackingOriginModeFlags AppSpaceOrigin()
{
    return Xr().appSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? kUnityXRInputTrackingOriginModeFloor : kUnityXRInputTrackingOriginModeDevice;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API Tick(UnitySubsystemHandle handle, void* userData, UnityXRInputUpdateType updateType)
{
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API FillDeviceDefinition(UnitySubsystemHandle handle, void* userData,
                                                                        UnityXRInternalInputDeviceId id, UnityXRInputDeviceDefinition* def)
{
    if (id != kHmdId) return kUnitySubsystemErrorCodeFailure;
    s_input->DeviceDefinition_SetName(def, "OpenXR Head Tracking (Linux)");
    s_input->DeviceDefinition_SetManufacturer(def, "unity-openxr-linux");
    s_input->DeviceDefinition_SetCharacteristics(
        def, (UnityXRInputDeviceCharacteristics)(kUnityXRInputDeviceCharacteristicsHeadMounted | kUnityXRInputDeviceCharacteristicsTrackedDevice));
    // the order must match HmdFeature
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Is Tracked", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsageIsTracked);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Tracking State", kUnityXRInputFeatureTypeDiscreteStates, kUnityXRInputFeatureUsageTrackingState);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Device Position", kUnityXRInputFeatureTypeAxis3D, kUnityXRInputFeatureUsageDevicePosition);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Device Rotation", kUnityXRInputFeatureTypeRotation, kUnityXRInputFeatureUsageDeviceRotation);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Center Eye Position", kUnityXRInputFeatureTypeAxis3D, kUnityXRInputFeatureUsageCenterEyePosition);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Center Eye Rotation", kUnityXRInputFeatureTypeRotation, kUnityXRInputFeatureUsageCenterEyeRotation);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Left Eye Position", kUnityXRInputFeatureTypeAxis3D, kUnityXRInputFeatureUsageLeftEyePosition);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Left Eye Rotation", kUnityXRInputFeatureTypeRotation, kUnityXRInputFeatureUsageLeftEyeRotation);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Right Eye Position", kUnityXRInputFeatureTypeAxis3D, kUnityXRInputFeatureUsageRightEyePosition);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Right Eye Rotation", kUnityXRInputFeatureTypeRotation, kUnityXRInputFeatureUsageRightEyeRotation);
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API UpdateDeviceState(UnitySubsystemHandle handle, void* userData, UnityXRInternalInputDeviceId id,
                                                                     UnityXRInputUpdateType updateType, UnityXRInputDeviceState* state)
{
    if (id != kHmdId) return kUnitySubsystemErrorCodeFailure;
    XrPosef head;
    XrView views[2];
    bool tracked = LatestHead(head, views);
    s_input->DeviceState_SetBinaryValue(state, kIsTracked, tracked);
    s_input->DeviceState_SetDiscreteStateValue(state, kTrackingState,
                                               tracked ? (kUnityXRInputTrackingStatePosition | kUnityXRInputTrackingStateRotation) : 0);
    if (!tracked) return kUnitySubsystemErrorCodeSuccess;
    UnityXRPose h = ToUnity(head);
    UnityXRPose l = ToUnity(views[0].pose);
    UnityXRPose r = ToUnity(views[1].pose);
    s_input->DeviceState_SetAxis3DValue(state, kDevicePosition, h.position);
    s_input->DeviceState_SetRotationValue(state, kDeviceRotation, h.rotation);
    s_input->DeviceState_SetAxis3DValue(state, kCenterEyePosition, h.position);
    s_input->DeviceState_SetRotationValue(state, kCenterEyeRotation, h.rotation);
    s_input->DeviceState_SetAxis3DValue(state, kLeftEyePosition, l.position);
    s_input->DeviceState_SetRotationValue(state, kLeftEyeRotation, l.rotation);
    s_input->DeviceState_SetAxis3DValue(state, kRightEyePosition, r.position);
    s_input->DeviceState_SetRotationValue(state, kRightEyeRotation, r.rotation);
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API HandleEvent(UnitySubsystemHandle handle, void* userData, unsigned int eventType,
                                                               UnityXRInternalInputDeviceId id, void* buffer, unsigned int size)
{
    return kUnitySubsystemErrorCodeFailure; // no events
}

// The app space is fixed when the session is created (STAGE, else LOCAL): only that origin mode is supported.
static UnitySubsystemErrorCode UNITY_INTERFACE_API QueryTrackingOriginMode(UnitySubsystemHandle handle, void* userData,
                                                                           UnityXRInputTrackingOriginModeFlags* mode)
{
    *mode = s_originMode;
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API QuerySupportedTrackingOriginModes(UnitySubsystemHandle handle, void* userData,
                                                                                     UnityXRInputTrackingOriginModeFlags* modes)
{
    *modes = AppSpaceOrigin();
    return kUnitySubsystemErrorCodeSuccess;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API HandleSetTrackingOriginMode(UnitySubsystemHandle handle, void* userData,
                                                                               UnityXRInputTrackingOriginModeFlags mode)
{
    if (mode != AppSpaceOrigin())
    {
        LogWarning("input: tracking origin mode %d not supported (the app space gives %d)", (int)mode, (int)AppSpaceOrigin());
        return kUnitySubsystemErrorCodeFailure;
    }
    s_originMode = mode;
    return kUnitySubsystemErrorCodeSuccess;
}

// --- lifecycle -------------------------------------------------------------------------------------------------------------

static UnitySubsystemErrorCode UNITY_INTERFACE_API Initialize(UnitySubsystemHandle handle, void* data)
{
    Log("input Initialize");
    UnityXRInputProvider p{};
    p.userData = nullptr;
    p.Tick = Tick;
    p.FillDeviceDefinition = FillDeviceDefinition;
    p.UpdateDeviceState = UpdateDeviceState;
    p.HandleEvent = HandleEvent;
    p.QueryTrackingOriginMode = QueryTrackingOriginMode;
    p.QuerySupportedTrackingOriginModes = QuerySupportedTrackingOriginModes;
    p.HandleSetTrackingOriginMode = HandleSetTrackingOriginMode;
    return s_input->RegisterInputProvider(handle, &p);
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API Start(UnitySubsystemHandle handle, void* data)
{
    s_originMode = AppSpaceOrigin();
    Log("input Start: HMD connected, tracking origin %s", s_originMode == kUnityXRInputTrackingOriginModeFloor ? "Floor" : "Device");
    s_input->InputSubsystem_DeviceConnected(handle, kHmdId);
    return kUnitySubsystemErrorCodeSuccess;
}

static void UNITY_INTERFACE_API Stop(UnitySubsystemHandle handle, void* data)
{
    Log("input Stop");
    s_input->InputSubsystem_DeviceDisconnected(handle, kHmdId);
}

static void UNITY_INTERFACE_API Shutdown(UnitySubsystemHandle handle, void* data) { Log("input Shutdown"); }

bool RegisterInputLifecycle(IUnityInterfaces* interfaces, const char* pluginName, const char* id)
{
    s_input = interfaces->Get<IUnityXRInputInterface>();
    if (!s_input)
    {
        LogError("no IUnityXRInputInterface");
        return false;
    }
    static UnityLifecycleProvider lifecycle{};
    lifecycle.userData = nullptr;
    lifecycle.Initialize = Initialize;
    lifecycle.Start = Start;
    lifecycle.Stop = Stop;
    lifecycle.Shutdown = Shutdown;
    UnitySubsystemErrorCode err = s_input->RegisterLifecycleProvider(pluginName, id, &lifecycle);
    Log("input lifecycle provider %s: %d (1 is expected before the subsystem manifests are read)", id, (int)err);
    return err == kUnitySubsystemErrorCodeSuccess || err == kUnitySubsystemErrorCodeFailure;
}
} // namespace oxrl
