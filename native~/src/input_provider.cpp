// IUnityXRInput provider: the head-mounted display, so that Unity's camera follows the head (TrackedPoseDriver on the center
// eye), and the two controllers (OpenXR actions, see actions.cpp), read by the app with InputDevices.GetDeviceAtXRNode.
// Poses are in the app space at the predicted display time of the current frame, located by the display provider in
// BeginFrame, so the camera and the projection layer use the same head pose.
// A controller is connected while its hand has an interaction profile and the session is focused.

#include "input_provider.h"

#include "IUnityXRInput.h"

#include "actions.h"
#include "convert.h"
#include "log.h"
#include "xr.h"

namespace oxrl
{
static IUnityXRInputInterface* s_input = nullptr;

static constexpr UnityXRInternalInputDeviceId kHmdId = 1;
static constexpr UnityXRInternalInputDeviceId kHandId[2] = {2, 3}; // left, right
static bool s_handConnected[2] = {false, false};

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

// features of a controller, in the order of FillDeviceDefinition
enum HandFeature : UnityXRInputFeatureIndex
{
    kHandIsTracked,
    kHandTrackingState,
    kHandDevicePosition,
    kHandDeviceRotation,
    kHandPointerPosition,
    kHandPointerRotation,
    kHandPrimary2DAxis,
    kHandPrimary2DAxisClick,
    kHandTrigger,
    kHandTriggerButton,
    kHandGrip,
    kHandGripButton,
    kHandPrimaryButton,
    kHandSecondaryButton,
    kHandMenuButton,
};

static int HandOf(UnityXRInternalInputDeviceId id) { return id == kHandId[0] ? 0 : id == kHandId[1] ? 1 : -1; }

static UnityXRInputTrackingOriginModeFlags s_originMode = kUnityXRInputTrackingOriginModeFloor;

static UnityXRInputTrackingOriginModeFlags AppSpaceOrigin()
{
    return Xr().appSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? kUnityXRInputTrackingOriginModeFloor : kUnityXRInputTrackingOriginModeDevice;
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API Tick(UnitySubsystemHandle handle, void* userData, UnityXRInputUpdateType updateType)
{
    if (updateType != kUnityXRInputUpdateTypeDynamic) return kUnitySubsystemErrorCodeSuccess;
    for (int h = 0; h < 2; h++)
    {
        bool active = LatestHand(h).active;
        if (active == s_handConnected[h]) continue;
        s_handConnected[h] = active;
        Log("input: %s controller %s", h == 0 ? "left" : "right", active ? "connected" : "disconnected");
        if (active)
            s_input->InputSubsystem_DeviceConnected(handle, kHandId[h]);
        else
            s_input->InputSubsystem_DeviceDisconnected(handle, kHandId[h]);
    }
    return kUnitySubsystemErrorCodeSuccess;
}

static void FillHandDefinition(int h, UnityXRInputDeviceDefinition* def)
{
    s_input->DeviceDefinition_SetName(def, h == 0 ? "OpenXR Controller (Linux) Left" : "OpenXR Controller (Linux) Right");
    s_input->DeviceDefinition_SetManufacturer(def, "unity-openxr-linux");
    s_input->DeviceDefinition_SetCharacteristics(
        def, (UnityXRInputDeviceCharacteristics)(kUnityXRInputDeviceCharacteristicsHeldInHand | kUnityXRInputDeviceCharacteristicsTrackedDevice |
                                                 kUnityXRInputDeviceCharacteristicsController |
                                                 (h == 0 ? kUnityXRInputDeviceCharacteristicsLeft : kUnityXRInputDeviceCharacteristicsRight)));
    // the order must match HandFeature
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Is Tracked", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsageIsTracked);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Tracking State", kUnityXRInputFeatureTypeDiscreteStates, kUnityXRInputFeatureUsageTrackingState);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Device Position", kUnityXRInputFeatureTypeAxis3D, kUnityXRInputFeatureUsageDevicePosition);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Device Rotation", kUnityXRInputFeatureTypeRotation, kUnityXRInputFeatureUsageDeviceRotation);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Pointer Position", kUnityXRInputFeatureTypeAxis3D, "PointerPosition");
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Pointer Rotation", kUnityXRInputFeatureTypeRotation, "PointerRotation");
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Thumbstick", kUnityXRInputFeatureTypeAxis2D, kUnityXRInputFeatureUsagePrimary2DAxis);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Thumbstick Click", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsagePrimary2DAxisClick);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Trigger", kUnityXRInputFeatureTypeAxis1D, kUnityXRInputFeatureUsageTrigger);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Trigger Button", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsageTriggerButton);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Grip", kUnityXRInputFeatureTypeAxis1D, kUnityXRInputFeatureUsageGrip);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Grip Button", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsageGripButton);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Primary Button", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsagePrimaryButton);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Secondary Button", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsageSecondaryButton);
    s_input->DeviceDefinition_AddFeatureWithUsage(def, "Menu Button", kUnityXRInputFeatureTypeBinary, kUnityXRInputFeatureUsageMenuButton);
}

static void UpdateHandState(int h, UnityXRInputDeviceState* state)
{
    HandState s = LatestHand(h);
    bool tracked = s.active && s.gripValid;
    s_input->DeviceState_SetBinaryValue(state, kHandIsTracked, tracked);
    s_input->DeviceState_SetDiscreteStateValue(state, kHandTrackingState,
                                               tracked ? (kUnityXRInputTrackingStatePosition | kUnityXRInputTrackingStateRotation) : 0);
    if (s.gripValid)
    {
        UnityXRPose g = ToUnity(s.grip);
        s_input->DeviceState_SetAxis3DValue(state, kHandDevicePosition, g.position);
        s_input->DeviceState_SetRotationValue(state, kHandDeviceRotation, g.rotation);
    }
    if (s.aimValid)
    {
        UnityXRPose a = ToUnity(s.aim);
        s_input->DeviceState_SetAxis3DValue(state, kHandPointerPosition, a.position);
        s_input->DeviceState_SetRotationValue(state, kHandPointerRotation, a.rotation);
    }
    s_input->DeviceState_SetAxis2DValue(state, kHandPrimary2DAxis, {s.stick.x, s.stick.y});
    s_input->DeviceState_SetBinaryValue(state, kHandPrimary2DAxisClick, s.stickClick);
    s_input->DeviceState_SetAxis1DValue(state, kHandTrigger, s.trigger);
    s_input->DeviceState_SetBinaryValue(state, kHandTriggerButton, s.trigger > 0.5f);
    s_input->DeviceState_SetAxis1DValue(state, kHandGrip, s.squeeze);
    s_input->DeviceState_SetBinaryValue(state, kHandGripButton, s.squeeze > 0.5f);
    s_input->DeviceState_SetBinaryValue(state, kHandPrimaryButton, s.primary);
    s_input->DeviceState_SetBinaryValue(state, kHandSecondaryButton, s.secondary);
    s_input->DeviceState_SetBinaryValue(state, kHandMenuButton, s.menu);
}

static UnitySubsystemErrorCode UNITY_INTERFACE_API FillDeviceDefinition(UnitySubsystemHandle handle, void* userData,
                                                                        UnityXRInternalInputDeviceId id, UnityXRInputDeviceDefinition* def)
{
    if (HandOf(id) >= 0)
    {
        FillHandDefinition(HandOf(id), def);
        return kUnitySubsystemErrorCodeSuccess;
    }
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
    if (HandOf(id) >= 0)
    {
        UpdateHandState(HandOf(id), state);
        return kUnitySubsystemErrorCodeSuccess;
    }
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
    for (int h = 0; h < 2; h++)
        if (s_handConnected[h]) s_input->InputSubsystem_DeviceDisconnected(handle, kHandId[h]);
    s_handConnected[0] = s_handConnected[1] = false;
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
