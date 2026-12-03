#pragma once
// OpenXR actions for the two controllers: one action set, bindings for the Oculus Touch controller (what
// electric-maple exposes) and the KHR simple controller, synced and located once per frame at the predicted display time.

#include "xr.h"

namespace oxrl
{
struct HandState
{
    bool active = false;     // focused and the hand has an interaction profile: the controller is connected
    bool poseActive = false; // the grip pose action is active
    bool gripValid = false, aimValid = false;
    XrPosef grip{{0, 0, 0, 1}, {0, 0, 0}}; // in the app space
    XrPosef aim{{0, 0, 0, 1}, {0, 0, 0}};
    XrVector2f stick{0, 0};
    float trigger = 0, squeeze = 0;
    bool primary = false, secondary = false, menu = false, stickClick = false;
};

// Instance level, once, after CreateInstance (action set, actions, suggested bindings).
bool CreateActions();
// Session level, after xrCreateSession: attach the action set, create the grip and aim spaces.
bool AttachActions();
void DestroyActionSpaces();
// With XrState::mutex held: xrSyncActions and locate the controllers at `time` (BeginFrame).
void SyncActions(XrTime time);
// With XrState::mutex held: XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED.
void OnInteractionProfileChanged();
// The latest state of a hand (0 left, 1 right), for the input provider (main thread).
HandState LatestHand(int hand);
} // namespace oxrl
