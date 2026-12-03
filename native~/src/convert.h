#pragma once
// OpenXR <-> Unity conversions and pose math.
// OpenXR is right-handed (+Y up, -Z forward), Unity left-handed (+Y up, +Z forward): mirror the Z axis, so a position
// (x, y, z) becomes (x, y, -z) and a rotation quaternion (x, y, z, w) becomes (-x, -y, z, w).

#include <cmath>

#include "UnityXRTypes.h"
#include "xr.h"

namespace oxrl
{
inline XrQuaternionf QuatMul(const XrQuaternionf& a, const XrQuaternionf& b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

inline XrQuaternionf QuatConj(const XrQuaternionf& q) { return {-q.x, -q.y, -q.z, q.w}; }

inline XrVector3f Rotate(const XrQuaternionf& q, const XrVector3f& v)
{
    XrQuaternionf p{v.x, v.y, v.z, 0.0f};
    XrQuaternionf r = QuatMul(QuatMul(q, p), QuatConj(q));
    return {r.x, r.y, r.z};
}

// a then b: the pose b expressed in the frame of a, brought to the parent of a
inline XrPosef PoseMul(const XrPosef& a, const XrPosef& b)
{
    XrVector3f p = Rotate(a.orientation, b.position);
    return {QuatMul(a.orientation, b.orientation), {a.position.x + p.x, a.position.y + p.y, a.position.z + p.z}};
}

inline XrPosef PoseInverse(const XrPosef& a)
{
    XrQuaternionf qi = QuatConj(a.orientation);
    XrVector3f p = Rotate(qi, a.position);
    return {qi, {-p.x, -p.y, -p.z}};
}

inline XrPosef IdentityPose() { return {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}}; }

inline UnityXRVector3 ToUnity(const XrVector3f& v) { return {v.x, v.y, -v.z}; }
inline UnityXRVector4 ToUnity(const XrQuaternionf& q) { return {-q.x, -q.y, q.z, q.w}; }
inline UnityXRPose ToUnity(const XrPosef& p) { return {ToUnity(p.position), ToUnity(p.orientation)}; }

// XrFovf angles are in radians, angleLeft and angleDown negative; Unity's half angles are the tangents, same signs.
inline UnityXRProjection ToUnityProjection(const XrFovf& f)
{
    UnityXRProjection p{};
    p.type = kUnityXRProjectionTypeHalfAngles;
    p.data.halfAngles.left = std::tan(f.angleLeft);
    p.data.halfAngles.right = std::tan(f.angleRight);
    p.data.halfAngles.top = std::tan(f.angleUp);
    p.data.halfAngles.bottom = std::tan(f.angleDown);
    return p;
}
} // namespace oxrl
