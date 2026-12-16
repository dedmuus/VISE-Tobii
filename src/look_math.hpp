// look_math.hpp -- pure, platform-free math for Tobii look-around.
// Turns a head pose (degrees) and a gaze point (0..1 screen coords) into a
// camera offset (degrees). Unit-tested on Linux in tests/look_math_test.cpp.
#pragma once

#include <algorithm>
#include <cmath>

namespace tfp {

struct LookSettings {
    // "starcitizen" (default) = head + eyes blended like Star Citizen's Tobii look,
    // "classic" = head look plus an eye nudge only at the screen edges.
    bool  sc_style          = true;
    float input_mix         = 0.5f;   // SC "Input Mix": 1 = head only, 0 = eyes only
    float camera_boost      = 1.0f;   // SC "Camera Boost": extra head sensitivity (1 = +100%) when eyes and head go the same way
    float boost_deadzone    = 0.3f;   // SC "Camera Boost Deadzone": 0..1 from screen centre before boost starts
    float center_stabilization = 0.4f;// SC "Center Stabilization": 0..1, bigger steady zone in the middle
    bool  auto_center       = true;   // SC "Auto Center": slowly re-learns straight ahead
    float auto_center_time_s= 20.0f;
    // Head tracking
    bool  head_enabled      = true;
    float head_deadzone_deg = 1.0f;   // ignore small head wobble
    float head_range_yaw    = 25.0f;  // head turn (deg) that gives the full camera turn
    float head_range_pitch  = 15.0f;
    float max_yaw_deg       = 120.0f;  // biggest camera turn left/right from head
    float max_pitch_deg     = 50.0f;  // biggest camera tilt up/down from head
    float curve             = 1.4f;   // >1 = gentle near centre, faster near the edge
    bool  invert_yaw        = false;
    bool  invert_pitch      = false;

    // Eye (gaze) tracking: looking near the screen edge nudges the camera
    bool  gaze_enabled      = true;
    float gaze_deadzone     = 0.55f;  // 0..1 of half-screen; centre area that does nothing
    float gaze_max_yaw_deg  = 15.0f;
    float gaze_max_pitch_deg= 8.0f;

    // Smoothing (seconds; bigger = smoother but laggier)
    float head_smoothing_s  = 0.07f;
    float gaze_smoothing_s  = 0.20f;
    float return_time_s     = 0.35f;
    float gaze_fixation_s   = 0.12f;  // eyes must settle this long before the view follows (0 = off)
    float gaze_fixation_radius = 0.06f; // how still (0..1 of screen) counts as "settled"  // how fast the view eases back when paused / tracking lost
};

struct HeadPose {      // degrees, positive yaw = head turned left, positive pitch = head up
    bool  valid = false;
    float yaw = 0.0f;
    float pitch = 0.0f;
};

struct Gaze {          // normalised screen coords, (0,0) top-left, (1,1) bottom-right
    bool  valid = false;
    float x = 0.5f;
    float y = 0.5f;
};

struct Offset {        // camera offset in degrees, positive yaw = left, positive pitch = up
    float yaw = 0.0f;
    float pitch = 0.0f;
};

inline float clampf(float v, float lo, float hi) { return std::min(hi, std::max(lo, v)); }

// Deadzone + range + power curve, keeps the sign. Result in [-1, 1].
inline float shape(float v, float deadzone, float range, float curve)
{
    if (!std::isfinite(v)) return 0.0f;
    const float a = std::fabs(v);
    if (a <= deadzone) return 0.0f;
    const float span = std::max(range - deadzone, 0.001f);
    float t = clampf((a - deadzone) / span, 0.0f, 1.0f);
    t = std::pow(t, std::max(curve, 0.1f));
    return v < 0.0f ? -t : t;
}

// Gaze edge push: 0 in the middle, ramps smoothly to +-1 at the screen edge.
inline float edge(float centred, float deadzone)
{
    if (!std::isfinite(centred)) return 0.0f;
    const float a = clampf(std::fabs(centred), 0.0f, 1.0f);
    if (a <= deadzone) return 0.0f;
    float t = (a - deadzone) / std::max(1.0f - deadzone, 0.001f);
    t = t * t * (3.0f - 2.0f * t);  // smoothstep
    return centred < 0.0f ? -t : t;
}

inline Offset head_offset(const HeadPose& h, const HeadPose& centre, const LookSettings& s)
{
    Offset o{};
    if (!s.head_enabled || !h.valid) return o;
    const float dy = h.yaw - centre.yaw;
    const float dp = h.pitch - centre.pitch;
    o.yaw = shape(dy, s.head_deadzone_deg, s.head_range_yaw, s.curve) * s.max_yaw_deg;
    o.pitch = shape(dp, s.head_deadzone_deg, s.head_range_pitch, s.curve) * s.max_pitch_deg;
    if (s.invert_yaw) o.yaw = -o.yaw;
    if (s.invert_pitch) o.pitch = -o.pitch;
    return o;
}

inline Offset gaze_offset(const Gaze& g, const LookSettings& s)
{
    Offset o{};
    if (!s.gaze_enabled || !g.valid) return o;
    const float cx = g.x * 2.0f - 1.0f;   // right = +
    const float cy = 1.0f - g.y * 2.0f;   // up = +
    // Looking at the right edge turns the camera right (negative yaw in GTA terms).
    o.yaw = -edge(cx, s.gaze_deadzone) * s.gaze_max_yaw_deg;
    o.pitch = edge(cy, s.gaze_deadzone) * s.gaze_max_pitch_deg;
    if (s.invert_yaw) o.yaw = -o.yaw;
    if (s.invert_pitch) o.pitch = -o.pitch;
    return o;
}

// Star Citizen style: camera angle = max * (mix * head + (1 - mix) * eyes),
// with gaze-driven boost of head sensitivity and a stabilised centre.
inline Offset sc_offset(const HeadPose& h, const HeadPose& centre, const Gaze& g, const LookSettings& s)
{
    Offset o{};
    const float stab = clampf(s.center_stabilization, 0.0f, 1.0f);
    const float mix = clampf(s.input_mix, 0.0f, 1.0f);
    const bool head_ok = s.head_enabled && h.valid;
    const bool gaze_ok = s.gaze_enabled && g.valid;
    // Eyes: -1..1 across the screen (right +, up +), with a small stabilised middle.
    float gx = 0.0f, gy = 0.0f;
    if (gaze_ok) {
        const float cx = clampf(g.x * 2.0f - 1.0f, -1.0f, 1.0f);
        const float cy = clampf(1.0f - g.y * 2.0f, -1.0f, 1.0f);
        const float dz = 0.05f + 0.25f * stab;
        gx = shape(cx, dz, 1.0f, 1.0f + stab);
        gy = shape(cy, dz, 1.0f, 1.0f + stab);
    }
    // Head: -1..1 over the head range (left +, up +).
    float hy = 0.0f, hp = 0.0f;
    if (head_ok) {
        const float dz = s.head_deadzone_deg + 4.0f * stab;
        hy = shape(h.yaw - centre.yaw, dz, s.head_range_yaw, s.curve);
        hp = shape(h.pitch - centre.pitch, dz, s.head_range_pitch, s.curve);
        // Camera Boost: eyes toward the edge in the same direction as the head turn.
        if (gaze_ok && s.camera_boost > 0.0f) {
            const float ey = -edge(clampf(g.x * 2.0f - 1.0f, -1.0f, 1.0f), s.boost_deadzone);  // left +
            const float ep = edge(clampf(1.0f - g.y * 2.0f, -1.0f, 1.0f), s.boost_deadzone);
            if (ey * hy > 0.0f) hy *= 1.0f + s.camera_boost * std::fabs(ey);
            if (ep * hp > 0.0f) hp *= 1.0f + s.camera_boost * std::fabs(ep);
        }
    }
    // When one input is missing, the other gets the full range.
    float wh = mix, we = 1.0f - mix;
    if (!head_ok) { wh = 0.0f; we = gaze_ok ? 1.0f : 0.0f; }
    if (!gaze_ok) { we = 0.0f; wh = head_ok ? 1.0f : 0.0f; }
    o.yaw = (wh * hy + we * -gx) * s.max_yaw_deg;
    o.pitch = (wh * hp + we * gy) * s.max_pitch_deg;
    o.yaw = clampf(o.yaw, -170.0f, 170.0f);
    o.pitch = clampf(o.pitch, -80.0f, 80.0f);
    if (s.invert_yaw) o.yaw = -o.yaw;
    if (s.invert_pitch) o.pitch = -o.pitch;
    return o;
}

// Auto centre: while the head is near the centre, let the centre creep toward it.
inline void auto_center(HeadPose& centre, const HeadPose& h, float dt, const LookSettings& s)
{
    if (!s.auto_center || !h.valid || !centre.valid) return;
    if (std::fabs(h.yaw - centre.yaw) > 8.0f || std::fabs(h.pitch - centre.pitch) > 6.0f) return;
    const float k = 1.0f - std::exp(-dt / std::max(s.auto_center_time_s, 1.0f));
    centre.yaw += (h.yaw - centre.yaw) * k;
    centre.pitch += (h.pitch - centre.pitch) * k;
}

// Frame-rate independent exponential smoothing toward target.
inline float approach(float current, float target, float dt, float time_constant)
{
    if (!std::isfinite(target)) return current;
    if (!(dt > 0.0f) || !std::isfinite(dt)) return current;
    if (time_constant <= 0.0001f) return target;
    const float k = 1.0f - std::exp(-dt / time_constant);
    return current + (target - current) * k;
}

// Critically damped spring: smooth start AND smooth stop, no overshoot.
// time_s is roughly how long it takes to settle on a new target.
struct Spring {
    float x = 0.0f, v = 0.0f;
    void reset(float to = 0.0f) { x = to; v = 0.0f; }
    void update(float target, float dt, float time_s)
    {
        if (!std::isfinite(target) || !(dt > 0.0f)) return;
        if (time_s <= 0.0001f) { x = target; v = 0.0f; return; }
        const float w = 4.0f / time_s;               // settles to ~2% in time_s
        const float e = std::exp(-w * dt);
        const float c = x - target;
        const float t = (v + w * c) * dt;
        v = (v - w * t) * e;
        x = target + (c + t) * e;
    }
};

// Keeps the eye point steady during quick glances (saccades) and only follows
// where your eyes settle (fixations), like Star Citizen's calmer eye look.
struct FixationFilter {
    float x = 0.5f, y = 0.5f;          // settled gaze point
    float cx = 0.5f, cy = 0.5f;        // candidate
    float held = 0.0f;
    bool have = false;
    void update(const Gaze& g, float dt, float radius, float settle_s)
    {
        if (!g.valid) return;
        if (!have) { x = cx = g.x; y = cy = g.y; have = true; return; }
        const float dx = g.x - cx, dy = g.y - cy;
        if (dx * dx + dy * dy > radius * radius) { cx = g.x; cy = g.y; held = 0.0f; return; }
        // Inside the candidate area: average it in, and accept once it has settled.
        cx += (g.x - cx) * 0.2f;
        cy += (g.y - cy) * 0.2f;
        held += dt;
        if (held >= settle_s) { x = cx; y = cy; }
    }
    Gaze settled(bool valid) const { Gaze g{}; g.valid = valid && have; g.x = x; g.y = y; return g; }
};

// Smooth 0..1 ramp.
inline float smoothstep01(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

// Wrap an angle in degrees to (-180, 180].
inline float wrap180(float d)
{
    if (!std::isfinite(d)) return 0.0f;
    d = std::fmod(d + 180.0f, 360.0f);
    if (d < 0.0f) d += 360.0f;
    return d - 180.0f;
}

// Running average used for automatic recentring at start-up.
struct CentreCalibrator {
    float sum_yaw = 0.0f, sum_pitch = 0.0f;
    int n = 0;
    void reset() { sum_yaw = sum_pitch = 0.0f; n = 0; }
    void add(const HeadPose& h) { if (h.valid) { sum_yaw += h.yaw; sum_pitch += h.pitch; ++n; } }
    bool ready(int need) const { return n >= need; }
    HeadPose centre() const {
        HeadPose c{};
        if (n > 0) { c.valid = true; c.yaw = sum_yaw / n; c.pitch = sum_pitch / n; }
        return c;
    }
};

} // namespace tfp
