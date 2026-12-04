#include "actions.h"

#include <cstring>
#include <vector>

#include "log.h"

namespace oxrl
{
namespace
{
struct Actions
{
    XrActionSet set = XR_NULL_HANDLE;
    XrPath hands[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrAction grip = XR_NULL_HANDLE, aim = XR_NULL_HANDLE;
    XrAction stick = XR_NULL_HANDLE, trigger = XR_NULL_HANDLE, squeeze = XR_NULL_HANDLE;
    XrAction primary = XR_NULL_HANDLE, secondary = XR_NULL_HANDLE, menu = XR_NULL_HANDLE, stickClick = XR_NULL_HANDLE;
    XrSpace gripSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    XrSpace aimSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    bool hasProfile[2] = {false, false};
    HandState state[2];
    // short tracking dropouts (the client leaves a controller out of some tracking messages): keep the last valid pose
    XrTime lastGrip[2] = {0, 0}, lastAim[2] = {0, 0}; // display time of the last valid pose
    XrPosef heldGrip[2], heldAim[2];
    XrTime lostSince[2] = {0, 0};                       // grip invalid since (0: valid)
    uint32_t dropouts[2] = {0, 0}, longDropouts[2] = {0, 0};
    bool attached = false;
};

Actions& A()
{
    static Actions a;
    return a;
}

XrPath Path(const char* s)
{
    XrPath p = XR_NULL_PATH;
    XrResult r = xrStringToPath(Xr().instance, s, &p);
    if (XR_FAILED(r)) LogError("xrStringToPath(%s) failed: %s", s, ResultStr(r));
    return p;
}

bool MakeAction(const char* name, const char* localized, XrActionType type, XrAction& out)
{
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    strncpy(ci.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
    strncpy(ci.localizedActionName, localized, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
    ci.actionType = type;
    ci.countSubactionPaths = 2;
    ci.subactionPaths = A().hands;
    XrResult r = xrCreateAction(A().set, &ci, &out);
    if (XR_FAILED(r))
    {
        LogError("xrCreateAction(%s) failed: %s", name, ResultStr(r));
        return false;
    }
    return true;
}

struct Binding
{
    XrAction* action;
    const char* path;
};

bool Suggest(const char* profile, const std::vector<Binding>& list)
{
    std::vector<XrActionSuggestedBinding> b;
    for (const auto& e : list) b.push_back({*e.action, Path(e.path)});
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = Path(profile);
    sb.countSuggestedBindings = (uint32_t)b.size();
    sb.suggestedBindings = b.data();
    XrResult r = xrSuggestInteractionProfileBindings(Xr().instance, &sb);
    if (XR_FAILED(r))
    {
        LogError("bindings for %s rejected: %s", profile, ResultStr(r));
        return false;
    }
    return true;
}

bool PoseSpace(XrAction action, XrPath hand, XrSpace& out)
{
    XrActionSpaceCreateInfo ci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    ci.action = action;
    ci.subactionPath = hand;
    ci.poseInActionSpace.orientation.w = 1.0f;
    XrResult r = xrCreateActionSpace(Xr().session, &ci, &out);
    if (XR_FAILED(r))
    {
        LogError("xrCreateActionSpace failed: %s", ResultStr(r));
        return false;
    }
    return true;
}

bool GetBool(XrAction a, XrPath hand)
{
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = hand;
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(Xr().session, &gi, &s)) && s.isActive && s.currentState;
}

float GetFloat(XrAction a, XrPath hand)
{
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = hand;
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(Xr().session, &gi, &s)) && s.isActive ? s.currentState : 0.0f;
}

XrVector2f GetVec2(XrAction a, XrPath hand)
{
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = hand;
    XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(Xr().session, &gi, &s)) && s.isActive) return s.currentState;
    return {0.0f, 0.0f};
}

bool PoseActive(XrAction a, XrPath hand)
{
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = hand;
    XrActionStatePose s{XR_TYPE_ACTION_STATE_POSE};
    return XR_SUCCEEDED(xrGetActionStatePose(Xr().session, &gi, &s)) && s.isActive;
}

bool Locate(XrSpace space, XrTime time, XrPosef& out)
{
    XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
    if (XR_FAILED(xrLocateSpace(space, Xr().appSpace, time, &loc))) return false;
    const XrSpaceLocationFlags needed = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if ((loc.locationFlags & needed) != needed) return false;
    out = loc.pose;
    return true;
}
// A pose that is not valid this frame keeps the last valid one for kHoldNs: brief dropouts do not flicker the controller.
constexpr XrTime kHoldNs = 100000000; // 100 ms

void HoldPose(int h, XrTime time, bool valid, XrPosef& pose, XrTime& last, XrPosef& held, bool& outValid)
{
    (void)h;
    if (valid)
    {
        last = time;
        held = pose;
        outValid = true;
        return;
    }
    outValid = last != 0 && time - last <= kHoldNs;
    if (outValid) pose = held;
}

// dropout statistics of the grip pose: one log line per dropout longer than the hold time, a summary every 100 dropouts
void TrackDropout(int h, XrTime time, bool valid)
{
    Actions& a = A();
    if (!valid)
    {
        if (!a.lostSince[h]) a.lostSince[h] = time;
        return;
    }
    if (!a.lostSince[h]) return;
    double ms = (time - a.lostSince[h]) / 1e6;
    a.lostSince[h] = 0;
    a.dropouts[h]++;
    if (ms > kHoldNs / 1e6)
    {
        a.longDropouts[h]++;
        Log("input %s grip pose dropout of %.0f ms (longer than the %.0f ms hold)", h == 0 ? "left" : "right", ms, kHoldNs / 1e6);
    }
    if (a.dropouts[h] % 100 == 0)
        Log("input %s grip pose: %u dropouts, %u longer than %.0f ms", h == 0 ? "left" : "right", a.dropouts[h], a.longDropouts[h],
            kHoldNs / 1e6);
}

// one log line per button press/release and thumbstick push, to check the bindings from the player log
void LogChanges(int h, const HandState& o, const HandState& n)
{
    const char* side = h == 0 ? "left" : "right";
    auto button = [&](const char* name, bool was, bool is) {
        if (was != is) Log("input %s %s %s", side, name, is ? "pressed" : "released");
    };
    button("primary", o.primary, n.primary);
    button("secondary", o.secondary, n.secondary);
    button("menu", o.menu, n.menu);
    button("thumbstick click", o.stickClick, n.stickClick);
    button("trigger", o.trigger > 0.5f, n.trigger > 0.5f);
    button("squeeze", o.squeeze > 0.5f, n.squeeze > 0.5f);
    auto pushed = [](const XrVector2f& v) { return v.x * v.x + v.y * v.y > 0.25f; };
    if (pushed(o.stick) != pushed(n.stick))
        Log("input %s thumbstick %s (%.2f, %.2f)", side, pushed(n.stick) ? "pushed" : "centered", n.stick.x, n.stick.y);
    if (o.active != n.active) Log("input %s hand %s (sync %s)", side, n.active ? "active" : "inactive", n.active ? "focused" : "not focused or no profile");
    if (o.gripValid != n.gripValid) Log("input %s grip pose %s", side, n.gripValid ? "tracked" : "lost (held pose expired)");
}
} // namespace

bool CreateActions()
{
    Actions& a = A();
    if (a.set != XR_NULL_HANDLE) return true;
    XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
    strncpy(si.actionSetName, "gameplay", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    strncpy(si.localizedActionSetName, "Gameplay", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    XrResult r = xrCreateActionSet(Xr().instance, &si, &a.set);
    if (XR_FAILED(r))
    {
        LogError("xrCreateActionSet failed: %s", ResultStr(r));
        return false;
    }
    a.hands[0] = Path("/user/hand/left");
    a.hands[1] = Path("/user/hand/right");
    if (!MakeAction("grip_pose", "Grip pose", XR_ACTION_TYPE_POSE_INPUT, a.grip) ||
        !MakeAction("aim_pose", "Aim pose", XR_ACTION_TYPE_POSE_INPUT, a.aim) ||
        !MakeAction("thumbstick", "Thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT, a.stick) ||
        !MakeAction("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT, a.trigger) ||
        !MakeAction("squeeze", "Squeeze", XR_ACTION_TYPE_FLOAT_INPUT, a.squeeze) ||
        !MakeAction("primary", "Primary button", XR_ACTION_TYPE_BOOLEAN_INPUT, a.primary) ||
        !MakeAction("secondary", "Secondary button", XR_ACTION_TYPE_BOOLEAN_INPUT, a.secondary) ||
        !MakeAction("menu", "Menu button", XR_ACTION_TYPE_BOOLEAN_INPUT, a.menu) ||
        !MakeAction("thumbstick_click", "Thumbstick click", XR_ACTION_TYPE_BOOLEAN_INPUT, a.stickClick))
        return false;

    bool touch = Suggest("/interaction_profiles/oculus/touch_controller",
                         {{&a.grip, "/user/hand/left/input/grip/pose"},
                          {&a.grip, "/user/hand/right/input/grip/pose"},
                          {&a.aim, "/user/hand/left/input/aim/pose"},
                          {&a.aim, "/user/hand/right/input/aim/pose"},
                          {&a.stick, "/user/hand/left/input/thumbstick"},
                          {&a.stick, "/user/hand/right/input/thumbstick"},
                          {&a.trigger, "/user/hand/left/input/trigger/value"},
                          {&a.trigger, "/user/hand/right/input/trigger/value"},
                          {&a.squeeze, "/user/hand/left/input/squeeze/value"},
                          {&a.squeeze, "/user/hand/right/input/squeeze/value"},
                          {&a.primary, "/user/hand/left/input/x/click"},
                          {&a.primary, "/user/hand/right/input/a/click"},
                          {&a.secondary, "/user/hand/left/input/y/click"},
                          {&a.secondary, "/user/hand/right/input/b/click"},
                          {&a.menu, "/user/hand/left/input/menu/click"},
                          {&a.stickClick, "/user/hand/left/input/thumbstick/click"},
                          {&a.stickClick, "/user/hand/right/input/thumbstick/click"}});
    bool simple = Suggest("/interaction_profiles/khr/simple_controller",
                          {{&a.grip, "/user/hand/left/input/grip/pose"},
                           {&a.grip, "/user/hand/right/input/grip/pose"},
                           {&a.aim, "/user/hand/left/input/aim/pose"},
                           {&a.aim, "/user/hand/right/input/aim/pose"},
                           {&a.trigger, "/user/hand/left/input/select/click"},
                           {&a.trigger, "/user/hand/right/input/select/click"},
                           {&a.menu, "/user/hand/left/input/menu/click"},
                           {&a.menu, "/user/hand/right/input/menu/click"}});
    Log("actions: set gameplay, bindings oculus/touch_controller %s, khr/simple_controller %s", touch ? "ok" : "REJECTED",
        simple ? "ok" : "REJECTED");
    return touch || simple;
}

bool AttachActions()
{
    Actions& a = A();
    if (a.set == XR_NULL_HANDLE || Xr().session == XR_NULL_HANDLE) return false;
    XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    ai.countActionSets = 1;
    ai.actionSets = &a.set;
    XrResult r = xrAttachSessionActionSets(Xr().session, &ai);
    if (XR_FAILED(r))
    {
        LogError("xrAttachSessionActionSets failed: %s", ResultStr(r));
        return false;
    }
    for (int h = 0; h < 2; h++)
        if (!PoseSpace(a.grip, a.hands[h], a.gripSpace[h]) || !PoseSpace(a.aim, a.hands[h], a.aimSpace[h])) return false;
    a.attached = true;
    return true;
}

void DestroyActionSpaces()
{
    Actions& a = A();
    for (int h = 0; h < 2; h++)
    {
        if (a.gripSpace[h] != XR_NULL_HANDLE) xrDestroySpace(a.gripSpace[h]);
        if (a.aimSpace[h] != XR_NULL_HANDLE) xrDestroySpace(a.aimSpace[h]);
        a.gripSpace[h] = a.aimSpace[h] = XR_NULL_HANDLE;
        a.hasProfile[h] = false;
        a.state[h] = HandState{};
        a.lastGrip[h] = a.lastAim[h] = a.lostSince[h] = 0;
    }
    a.attached = false; // action sets stay attached to the destroyed session only; a new session attaches again
}

void SyncActions(XrTime time)
{
    Actions& a = A();
    if (!a.attached) return;
    XrActiveActionSet active{a.set, XR_NULL_PATH};
    XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
    si.countActiveActionSets = 1;
    si.activeActionSets = &active;
    XrResult r = xrSyncActions(Xr().session, &si);
    if (XR_FAILED(r))
    {
        LogError("xrSyncActions failed: %s", ResultStr(r));
        return;
    }
    const bool focused = r == XR_SUCCESS; // XR_SESSION_NOT_FOCUSED: no input
    for (int h = 0; h < 2; h++)
    {
        HandState s;
        XrPath hand = a.hands[h];
        // connected while focused with a profile; the grip pose activity flickers with no client, so it only gates tracking
        s.active = focused && a.hasProfile[h];
        s.poseActive = s.active && PoseActive(a.grip, hand);
        if (s.active)
        {
            bool grip = s.poseActive && Locate(a.gripSpace[h], time, s.grip);
            bool aim = s.poseActive && Locate(a.aimSpace[h], time, s.aim);
            HoldPose(h, time, grip, s.grip, a.lastGrip[h], a.heldGrip[h], s.gripValid);
            HoldPose(h, time, aim, s.aim, a.lastAim[h], a.heldAim[h], s.aimValid);
            TrackDropout(h, time, grip);
            s.stick = GetVec2(a.stick, hand);
            s.trigger = GetFloat(a.trigger, hand);
            s.squeeze = GetFloat(a.squeeze, hand);
            s.primary = GetBool(a.primary, hand);
            s.secondary = GetBool(a.secondary, hand);
            s.menu = GetBool(a.menu, hand);
            s.stickClick = GetBool(a.stickClick, hand);
        }
        LogChanges(h, a.state[h], s);
        a.state[h] = s;
    }
}

void OnInteractionProfileChanged()
{
    Actions& a = A();
    if (!a.attached) return;
    for (int h = 0; h < 2; h++)
    {
        XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE};
        XrResult r = xrGetCurrentInteractionProfile(Xr().session, a.hands[h], &ps);
        a.hasProfile[h] = XR_SUCCEEDED(r) && ps.interactionProfile != XR_NULL_PATH;
        char name[XR_MAX_PATH_LENGTH] = "none";
        uint32_t n = 0;
        if (a.hasProfile[h]) xrPathToString(Xr().instance, ps.interactionProfile, sizeof(name), &n, name);
        Log("interaction profile %s hand: %s", h == 0 ? "left" : "right", name);
    }
}

HandState LatestHand(int hand)
{
    std::lock_guard<std::mutex> lock(Xr().mutex);
    return A().state[hand];
}
} // namespace oxrl
