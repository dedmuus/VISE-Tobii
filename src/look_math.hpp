// look_math.hpp -- pure, platform-free math for Tobii look-around.
// Turns a head pose (degrees) and a gaze point (0..1 screen coords) into a
// camera offset (degrees). Unit-tested on Linux in tests/look_math_test.cpp.
#pragma once

#include <algorithm>
#include <cmath>

namespace tfp {

struct LookSettings {
    // Head tracking
    bool  head_enabled      = true;
    float head_deadzone_deg = 1.5f;   // ignore small head wobble
    float head_range_yaw    = 25.0f;  // head turn (deg) that gives the full camera turn
    float head_range_pitch  = 15.0f;
    float max_yaw_deg       = 90.0f;  // biggest camera turn left/right from head
    float max_pitch_deg     = 35.0f;  // biggest camera tilt up/down from head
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
    float gaze_smoothing_s  = 0.30f;
    float return_time_s     = 0.35f;  // how fast the view eases back when paused / tracking lost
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

// Frame-rate independent exponential smoothing toward target.
inline float approach(float current, float target, float dt, float time_constant)
{
    if (!std::isfinite(target)) return current;
    if (!(dt > 0.0f) || !std::isfinite(dt)) return current;
    if (time_constant <= 0.0001f) return target;
    const float k = 1.0f - std::exp(-dt / time_constant);
    return current + (target - current) * k;
}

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
