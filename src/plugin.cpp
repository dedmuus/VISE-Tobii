// plugin.cpp -- Tobii First Person for VISE (GTA VI 1.0.2.1, PC runners).
//
// When first person is on (VISE menu > First-Person View, native or Scripted
// Eye Cam), your head pose and eye gaze from a Tobii eye tracker turn the
// camera a little further -- "extended view" / look-around. Look back at the
// middle of the screen and the view returns.
//
// How the camera is moved: every tick we work out the wanted offset, and apply
// only the change since last tick on top of the gameplay camera's relative
// heading/pitch. Your mouse/stick keep working as usual; the offset just rides
// on top of it. When first person ends, the offset eases back to zero.
//
// Files (next to this .asi): tobii-first-person\tobii-first-person.ini / .log

#include <vise.hpp>
#include <vise_game.hpp>

#include "config.hpp"
#include "look_math.hpp"
#include "trackers.hpp"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr const char* kName = "tobii-first-person";
constexpr const char* kVersion = "0.4.1-test";
constexpr float kPi = 3.14159265358979f;
constexpr float kDegToRad = kPi / 180.0f;

namespace N = vise::natives;
constexpr uint64_t kShowHint = 0x56495345484E5431ULL;   // VISE::_SHOW_HINT (synthetic, VISE >= 0.3.1)

struct State {
    vise::Host host{nullptr};
    vise_handle_t tick{};
    tfp::Config cfg{};
    tfp::TrackerHub trackers;
    std::string dir;                    // <plugins>\tobii-first-person

    // logging
    std::mutex log_mu;
    std::deque<std::string> pending;    // lines from worker threads, forwarded to vise.log on tick
    std::ofstream log_file;

    // runtime
    bool on = true;
    bool toggle_down = false, recenter_down = false;
    tfp::HeadPose centre{};
    tfp::CentreCalibrator calib{};
    bool calibrating = true;
    tfp::Offset head_s{}, gaze_s{};     // smoothed parts
    tfp::Spring sh_yaw, sh_pitch, sg_yaw, sg_pitch;
    tfp::FixationFilter fix;
    tfp::Offset prev_want{};
    float resume = 1.0f;                // 0..1 fade-in after the player stops turning
    tfp::Offset applied{};              // degrees currently added to the camera
    bool active = false;
    int32_t last_timer = 0;
    double timer_still = 0.0;
    double status_clock = 0.0;
    float mouse_acc_x = 0.0f, mouse_acc_y = 0.0f;
    std::string last_reason = "starting";
    float look_hold = 0.0f;             // seconds left of "player is turning, keep off the camera"
};

State* g = nullptr;

void log_line(const std::string& s, bool from_tick)
{
    if (!g) return;
    std::lock_guard<std::mutex> lk(g->log_mu);
    if (g->log_file.is_open()) {
        g->log_file << s << '\n';
        g->log_file.flush();
    }
    if (from_tick) g->host.log(VISE_LOG_INFO, std::string(kName) + ": " + s);
    else g->pending.push_back(s);
}

void logf(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log_line(buf, true);
}

void flush_pending()
{
    std::deque<std::string> q;
    {
        std::lock_guard<std::mutex> lk(g->log_mu);
        q.swap(g->pending);
    }
    for (auto& s : q) g->host.log(VISE_LOG_INFO, std::string(kName) + ": " + s);
}

#ifdef _WIN32
std::string module_dir()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&module_dir), &self);
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(self, buf, MAX_PATH);
    std::wstring w(buf);
    const auto slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w.resize(slash);
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wpath(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

bool key_down(int vk) { return vk > 0 && (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool game_focused()
{
    const HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

void send_mouse(float dx_deg, float dy_deg)
{
    // Positive yaw = left, so turning right means moving the mouse right (+x).
    g->mouse_acc_x += -dx_deg * g->cfg.mouse_counts_per_degree;
    g->mouse_acc_y += -dy_deg * g->cfg.mouse_counts_per_degree;
    const long mx = static_cast<long>(g->mouse_acc_x);
    const long my = static_cast<long>(g->mouse_acc_y);
    if (mx == 0 && my == 0) return;
    g->mouse_acc_x -= static_cast<float>(mx);
    g->mouse_acc_y -= static_cast<float>(my);
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = mx;
    in.mi.dy = my;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof in);
}
#else
std::string module_dir() { return "."; }
bool key_down(int) { return false; }
bool game_focused() { return true; }
void send_mouse(float, float) {}
#endif

std::string read_or_create_config(const std::string& dir)
{
#ifdef _WIN32
    CreateDirectoryW(wpath(dir).c_str(), nullptr);
    const std::filesystem::path p(wpath(dir + "\\tobii-first-person.ini"));
    std::ifstream in(p, std::ios::binary);
#else
    const std::string p = dir + "/tobii-first-person.ini";
    std::ifstream in(p, std::ios::binary);
#endif
    if (in) {
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }
    std::ofstream out(p, std::ios::binary);
    out << tfp::default_config_text();
    return tfp::default_config_text();
}

void show_hint(const char* body)
{
    if (!g->cfg.show_hints) return;
    static char title[] = "Tobii look-around";
    static char text[128];
    std::snprintf(text, sizeof text, "%s", body);
    vise::NativeCall c{};
    (void)c.push_u64(static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(title)));
    (void)c.push_u64(static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(text)));
    (void)c.push_f32(2.5f);
    (void)c.push_u32(0u);
    (void)g->host.invoke_native(kShowHint, c);
}

void start_recenter()
{
    g->calib.reset();
    g->calibrating = true;
}

float wrap_pi(float a)
{
    if (!std::isfinite(a)) return 0.0f;
    a = std::fmod(a + kPi, 2.0f * kPi);
    if (a < 0.0f) a += 2.0f * kPi;
    return a - kPi;
}

int g_ctx = 0;                          // 0 on foot, 1 in a vehicle
double g_clock = 0.0;
double g_trace_until = 0.0;             // write a short camera trace to the log after entering a vehicle
double g_trace_next = 0.0;

void write_camera(const vise::game::NativeInvoker& inv, float th, float tp)
{
    const float wh = wrap_pi(th);
    const float wp = tfp::clampf(tp, -1.45f, 1.45f);
    if (g->cfg.camera_call == "set")
        inv.call<void>(N::CAMERA::_CAM_SET_GAMEPLAY_RELATIVE_HEADING_AND_PITCH, wh, wp, 1.0f);
    else
        inv.call<void>(N::CAMERA::_CUT_GAMEPLAY_CAM_TO_RELATIVE_HEADING_AND_PITCH, wh, wp);
}

// Moves the camera by (dyaw, dpitch) degrees.
void nudge_camera(const vise::game::NativeInvoker& inv, float dyaw, float dpitch)
{
    if (std::fabs(dyaw) < 0.01f && std::fabs(dpitch) < 0.01f) return;
    if (g->cfg.method == "mouse") {
        send_mouse(dyaw, dpitch);
        return;
    }
    const float h = inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_HEADING);
    const float p = inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_PITCH);
    if (!std::isfinite(h) || !std::isfinite(p)) return;
    // Both are radians in GTA VI 1.0.2.1 (VISE reverse-engineering notes).
    // If the camera is already pointing far behind (the game's look-behind, or a
    // vehicle camera swinging round), leave it alone instead of locking it there.
    if (std::fabs(h) > g->cfg.max_camera_heading_rad && std::fabs(g->applied.yaw) < 90.0f) return;
    write_camera(inv, wrap_pi(h + dyaw * kDegToRad), p + dpitch * kDegToRad);
}

uint32_t joaat(const char* s)
{
    uint32_t h = 0;
    for (; *s; ++s) {
        h += static_cast<uint8_t>(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

// How hard the player is turning the camera right now (0..1), stick or mouse.
float player_look_input(const vise::game::NativeInvoker& inv)
{
    static const uint32_t kLookLr = joaat("INPUT_LOOK_LR");
    static const uint32_t kLookUd = joaat("INPUT_LOOK_UD");
    float best = 0.0f;
    for (const uint32_t c : {kLookLr, kLookUd}) {
        for (const uint64_t fn : {N::PAD::GET_CONTROL_UNBOUND_NORMAL, N::PAD::GET_CONTROL_NORMAL}) {
            const float v = inv.call<float>(fn, static_cast<int32_t>(0), c);
            if (std::isfinite(v)) best = std::max(best, std::fabs(v));
        }
    }
    return best;
}

// ---- Vehicles ------------------------------------------------------------
// In-car logs showed the camera setter does not behave like on foot: writing
// (about) the current heading every frame ran the camera to the back seat. The
// likeliest reading is that in a vehicle the setter ADDS to the camera. We do not
// guess any more: after you sit down and the camera settles, one tiny test write
// tells us how this car's camera reacts, and we steer only in that way:
//   add      -> write only the change in your head look (stacks with the stick)
//   absolute -> read the camera, add the change, write it back (like on foot)
//   unknown  -> leave this car's camera alone (until you get in again)
// The stick always works; after using it the look fades back in. If the camera
// ever ends up far from where we expect, we stop for a moment and test again,
// never for good.
enum class VehMode { Settle, Probe, Add, Absolute, Unknown, Cooldown };
struct VehicleCam {
    VehMode mode = VehMode::Settle;
    double since = 0.0;                   // seconds in this stage
    float last_h = 0.0f;                  // degrees, settle tracking / probe start
    float probe_p = 0.0f, probe_p1 = 0.0f;
    int probe_frames = 0;
    bool pitch_add = false;               // pitch reacts by adding (can differ from heading)
    float applied_yaw = 0.0f, applied_pitch = 0.0f;   // what we have added to the camera
    float resume = 1.0f;
    bool check = false;                   // a write last frame we should check
    float expect_h = 0.0f;                // degrees we expect to read this frame
    float off = 0.0f;                     // seconds the camera has disagreed
    int problems = 0;
};
VehicleCam g_vc;
constexpr float kProbeDeg = 2.0f;

const char* veh_mode_name(VehMode m)
{
    switch (m) {
    case VehMode::Settle: return "settling";
    case VehMode::Probe: return "testing";
    case VehMode::Add: return "add";
    case VehMode::Absolute: return "absolute";
    case VehMode::Unknown: return "hands off";
    case VehMode::Cooldown: return "cooldown";
    }
    return "?";
}

void vehicle_reset(const vise::game::NativeInvoker&)
{
    g_vc = VehicleCam{};
}

float cam_h_deg(const vise::game::NativeInvoker& inv) { return inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_HEADING) / kDegToRad; }
float cam_p_deg(const vise::game::NativeInvoker& inv) { return inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_PITCH) / kDegToRad; }

void vehicle_stage(VehMode m)
{
    g_vc.mode = m;
    g_vc.since = 0.0;
}

void drive_vehicle_camera(const vise::game::NativeInvoker& inv, const tfp::Offset& want, bool hold, float dt)
{
    g_vc.since += dt;
    const float h = cam_h_deg(inv);
    const float p = cam_p_deg(inv);
    if (!std::isfinite(h) || !std::isfinite(p)) return;

    switch (g_vc.mode) {
    case VehMode::Settle:
    case VehMode::Cooldown: {
        // Wait until you have sat down, are not turning, and the camera is still.
        const bool moving = std::fabs(tfp::wrap180(h - g_vc.last_h)) > 0.6f || hold;
        g_vc.last_h = h;
        if (moving) { if (g_vc.since > 0.3) g_vc.since = 0.3; }
        const double wait = g_vc.mode == VehMode::Settle ? 1.5 : 2.0;
        if (g_vc.since >= wait && !moving) {
            if (std::fabs(h) > 100.0f) return;   // looking back on purpose: wait
            // One small test write: "2 degrees" as heading, pitch as it is.
            g_vc.last_h = h;
            g_vc.probe_p = p;
            write_camera(inv, kProbeDeg * kDegToRad, kProbeDeg * kDegToRad);
            g_vc.probe_frames = 0;
            vehicle_stage(VehMode::Probe);
        }
        return;
    }
    case VehMode::Probe: {
        // Two identical small writes, a few frames apart. A camera that takes the
        // value as-is ends at 2 both times; one that adds ends at +2 then +4.
        if (hold) {
            logf("vehicle: test interrupted by the stick; will test again");
            vehicle_stage(VehMode::Cooldown);
            return;
        }
        ++g_vc.probe_frames;
        if (g_vc.probe_frames == 4) {
            g_vc.expect_h = h;                   // after the first write
            g_vc.probe_p1 = p;
            write_camera(inv, kProbeDeg * kDegToRad, kProbeDeg * kDegToRad);
            return;
        }
        if (g_vc.probe_frames < 8) return;
        const float h0 = g_vc.last_h, h1 = g_vc.expect_h, h2 = h;
        const auto close_to = [](float a, float b) { return std::fabs(tfp::wrap180(a - b)) < 1.2f; };
        const float p0 = g_vc.probe_p, p1 = g_vc.probe_p1, p2 = p;
        VehMode m = VehMode::Unknown;
        if (close_to(h1, kProbeDeg) && close_to(h2, kProbeDeg)) m = VehMode::Absolute;
        else if (close_to(h1, h0 + kProbeDeg) && close_to(h2, h0 + 2.0f * kProbeDeg)) m = VehMode::Add;
        int pm = -1;                             // 0 as-is, 1 adds
        if (close_to(p1, kProbeDeg) && close_to(p2, kProbeDeg)) pm = 0;
        else if (close_to(p1, p0 + kProbeDeg) && close_to(p2, p0 + 2.0f * kProbeDeg)) pm = 1;
        if (pm < 0) m = VehMode::Unknown;
        g_vc.pitch_add = pm == 1;
        logf("vehicle: test writes: heading %.1f -> %.1f -> %.1f, pitch %.1f -> %.1f -> %.1f -> heading %s, pitch %s",
             h0, h1, h2, p0, p1, p2, veh_mode_name(m), pm == 1 ? "add" : pm == 0 ? "absolute" : "?");
        // The test moved the camera by only a few degrees: leave it there (no jump back).
        if (m == VehMode::Unknown) show_hint("Can't steer this car's camera");
        vehicle_stage(m);
        g_vc.applied_yaw = 0.0f;
        g_vc.applied_pitch = 0.0f;
        g_vc.resume = 0.0f;                      // fade the look in gently
        g_vc.check = false;
        g_vc.off = 0.0f;
        return;
    }
    case VehMode::Unknown:
        return;
    case VehMode::Add:
    case VehMode::Absolute:
        break;
    }

    // Did the last write land where we expected?
    if (g_vc.check && !hold) {
        const float err = std::fabs(tfp::wrap180(h - g_vc.expect_h));
        g_vc.off = err > 20.0f ? g_vc.off + dt : std::max(0.0f, g_vc.off - dt);
        if (g_vc.off > 0.1f) {
            ++g_vc.problems;
            logf("vehicle: camera went to %.1f, expected %.1f (mode %s); stopping, will test again", h, g_vc.expect_h, veh_mode_name(g_vc.mode));
            g_vc.check = false;
            g_vc.off = 0.0f;
            vehicle_stage(g_vc.problems >= 3 ? VehMode::Unknown : VehMode::Cooldown);
            if (g_vc.problems >= 3) show_hint("Can't steer this car's camera");
            return;
        }
    }
    g_vc.check = false;

    if (hold) {
        // Your stick moves the camera; our look offset stays inside it. Soak up our own
        // changes meanwhile so nothing jumps when you let go.
        g_vc.applied_yaw = want.yaw;
        g_vc.applied_pitch = want.pitch;
        g_vc.resume = 0.0f;
        return;
    }
    g_vc.resume = std::min(1.0f, g_vc.resume + dt / std::max(g->cfg.vehicle_return_time_s, 0.05f));

    float dyaw = want.yaw - g_vc.applied_yaw;
    float dpitch = want.pitch - g_vc.applied_pitch;
    if (std::fabs(dyaw) < 0.02f && std::fabs(dpitch) < 0.02f) return;
    const float fade = tfp::smoothstep01(g_vc.resume);
    const float max_move = g->cfg.max_speed_deg_s * 0.5f * std::max(fade, 0.03f) * dt;
    dyaw = tfp::clampf(dyaw, -max_move, max_move);
    dpitch = tfp::clampf(dpitch, -max_move, max_move);
    // Never push the camera past the car's side window toward the back seat.
    const float limit = g->cfg.vehicle_max_yaw + 10.0f;
    if ((h + dyaw > limit && dyaw > 0.0f) || (h + dyaw < -limit && dyaw < 0.0f)) dyaw = 0.0f;

    write_camera(inv, (g_vc.mode == VehMode::Add ? dyaw : h + dyaw) * kDegToRad,
                 (g_vc.pitch_add ? dpitch : p + dpitch) * kDegToRad);
    g_vc.applied_yaw += dyaw;
    g_vc.applied_pitch += dpitch;
    g_vc.check = true;
    g_vc.expect_h = h + dyaw;
}

// Why the look-around is off right now (empty = it should be on).
std::string inactive_reason(const vise::game::NativeInvoker& inv, bool paused)
{
    if (!g->cfg.enabled || !g->on) return "turned off";
    if (paused) return "game paused";
    if (g->cfg.only_when_focused && !game_focused()) return "game not focused";
    const auto ped = inv.call<vise::NativeHandle>(N::PLAYER::PLAYER_PED_ID);
    if (!ped.valid()) return "no player";
    if (!g->cfg.in_vehicles && inv.call<bool>(N::PED::IS_PED_IN_ANY_VEHICLE, ped, false)) return "in a vehicle";
    if (g->cfg.pause_while_aiming && inv.call<bool>(N::CAMERA::IS_FIRST_PERSON_AIM_CAM_ACTIVE)) return "aiming";
    if (g->cfg.activate == "always") return {};
    const bool fp_native = inv.call<bool>(N::CAMERA::_IS_IN_FULL_FIRST_PERSON_MODE) ||
                           inv.call<bool>(N::CAMERA::IS_FIRST_PERSON_CAMERA_ACTIVE, false, false, false);
    const bool fp_script = g->cfg.include_script_cam && !inv.call<bool>(N::CAMERA::IS_GAMEPLAY_CAM_RENDERING);
    if (fp_native || fp_script) return {};
    return "not in first person";
}

void VISE_CALL on_tick(void*, double dt_d)
{
    try {
        if (!g || !g->host) return;
        flush_pending();
        const vise::game::NativeInvoker inv(g->host);
        if (!inv.ready()) return;
        const float dt = (std::isfinite(dt_d) && dt_d > 0.0 && dt_d < 1.0) ? static_cast<float>(dt_d) : 0.016f;

        // Hotkeys
        const bool focused = game_focused();
        const bool td = focused && key_down(g->cfg.toggle_key);
        if (td && !g->toggle_down) {
            g->on = !g->on;
            logf("look-around %s", g->on ? "ON" : "OFF");
            show_hint(g->on ? "On" : "Off");
        }
        g->toggle_down = td;
        const bool rd = focused && key_down(g->cfg.recenter_key);
        if (rd && !g->recenter_down) {
            start_recenter();
            logf("recentring (keep looking at the middle of the screen)");
            show_hint("Recentred -- look at the middle of the screen");
        }
        g->recenter_down = rd;

        // Paused? (game timer stops while the pause menu is open)
        const int32_t gt = inv.call<int32_t>(N::MISC::GET_GAME_TIMER);
        g->timer_still = (gt == g->last_timer) ? g->timer_still + dt : 0.0;
        g->last_timer = gt;
        const float ft = inv.call<float>(N::MISC::GET_FRAME_TIME);
        const bool paused = ft <= 0.0f || g->timer_still > 0.15;
        if (paused) return;   // never touch the camera while paused

        const tfp::TrackerSample s = g->trackers.latest();
        tfp::HeadPose head = s.head;
        head.valid = head.valid && s.head_age_s < 0.5;
        tfp::Gaze gaze = s.gaze;
        gaze.valid = gaze.valid && s.gaze_age_s < 0.3;
        if (g->cfg.look.gaze_fixation_s > 0.0f) {
            g->fix.update(gaze, dt, g->cfg.look.gaze_fixation_radius, g->cfg.look.gaze_fixation_s);
            gaze = g->fix.settled(gaze.valid);
        }

        if (g->calibrating && head.valid) {
            g->calib.add(head);
            if (g->calib.ready(30)) {
                g->centre = g->calib.centre();
                g->calibrating = false;
                logf("centre set: head yaw %.1f, pitch %.1f (source %s)", g->centre.yaw, g->centre.pitch, s.source.c_str());
            }
        }

        const std::string why = inactive_reason(inv, paused);
        if (why != g->last_reason) {
            logf("%s", why.empty() ? "active" : ("idle: " + why).c_str());
            g->last_reason = why;
        }
        g->active = why.empty();

        tfp::LookSettings L = g->cfg.look;
        if (g_ctx == 1) {
            // Driving: calmer, mostly head. Your eyes are busy with the road.
            L.input_mix = g->cfg.vehicle_input_mix;
            L.max_yaw_deg = std::min(L.max_yaw_deg, g->cfg.vehicle_max_yaw);
            L.head_smoothing_s *= g->cfg.vehicle_smoothing;
            L.gaze_smoothing_s *= g->cfg.vehicle_smoothing;
        }
        tfp::Offset head_t{}, gaze_t{};
        if (g->active && !g->calibrating) {
            tfp::auto_center(g->centre, head, dt, L);
            if (L.sc_style) {
                // Head and eyes are blended into one target; smooth the eye part separately
                // so the eye responsiveness setting still applies.
                const tfp::Offset both = tfp::sc_offset(head, g->centre, gaze, L);
                // Eye share = what gaze alone gives (full range) times its weight in the mix.
                const bool head_in = head.valid && L.head_enabled;
                const tfp::Offset e = head_in ? tfp::sc_offset(tfp::HeadPose{}, g->centre, gaze, L) : tfp::Offset{};
                const float mixw = head_in ? (1.0f - L.input_mix) : 0.0f;
                gaze_t = {e.yaw * mixw, e.pitch * mixw};
                head_t = {both.yaw - gaze_t.yaw, both.pitch - gaze_t.pitch};
            } else {
                head_t = tfp::head_offset(head, g->centre, L);
                gaze_t = tfp::gaze_offset(gaze, L);
            }
        }
        const float head_tc = (g->active && head.valid) ? L.head_smoothing_s : L.return_time_s;
        const float gaze_tc = (g->active && gaze.valid) ? L.gaze_smoothing_s : L.return_time_s;
        // Springs: smooth start and smooth stop (no sudden snaps).
        g->sh_yaw.update(head_t.yaw, dt, head_tc * 3.0f);
        g->sh_pitch.update(head_t.pitch, dt, head_tc * 3.0f);
        g->sg_yaw.update(gaze_t.yaw, dt, gaze_tc * 3.0f);
        g->sg_pitch.update(gaze_t.pitch, dt, gaze_tc * 3.0f);
        g->head_s = {g->sh_yaw.x, g->sh_pitch.x};
        g->gaze_s = {g->sg_yaw.x, g->sg_pitch.x};

        tfp::Offset want{g->head_s.yaw + g->gaze_s.yaw, g->head_s.pitch + g->gaze_s.pitch};
        want.yaw = tfp::clampf(want.yaw, -170.0f, 170.0f);
        want.pitch = tfp::clampf(want.pitch, -80.0f, 80.0f);
        if (!g->active && std::fabs(want.yaw) < 0.5f && std::fabs(want.pitch) < 0.5f) { want = {}; g->head_s = {}; g->gaze_s = {}; g->sh_yaw.reset(); g->sh_pitch.reset(); g->sg_yaw.reset(); g->sg_pitch.reset(); }

        // Never fight the player's own turning: while the stick / mouse is turning the
        // camera (and a moment after), leave the camera alone. Moving it in the same
        // frame as the game reads look input throws that input away.
        const float look = player_look_input(inv);
        g->look_hold = look > g->cfg.look_input_threshold ? g->cfg.look_hold_s : std::max(0.0f, g->look_hold - dt);
        const bool hold = g->cfg.method == "camera" && g->look_hold > 0.0f;

        g_clock += dt;
        {
            const auto ped = inv.call<vise::NativeHandle>(N::PLAYER::PLAYER_PED_ID);
            const int ctx = (ped.valid() && inv.call<bool>(N::PED::IS_PED_IN_ANY_VEHICLE, ped, false)) ? 1 : 0;
            if (ctx != g_ctx) {
                g_ctx = ctx;
                logf("%s", ctx ? "entered a vehicle" : "on foot");
                if (ctx) { g_trace_until = g_clock + 20.0; vehicle_reset(inv); }
            }
        }
        if (g_clock < g_trace_until && g_clock >= g_trace_next) {
            g_trace_next = g_clock + 0.25;
            logf("vehicle trace: cam rel %.1f/%.1f  mode %s added %.1f  want %.1f/%.1f  turning %d",
                 inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_HEADING) / kDegToRad,
                 inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_PITCH) / kDegToRad,
                 veh_mode_name(g_vc.mode), g_vc.applied_yaw, want.yaw, want.pitch, hold ? 1 : 0);
        }

        const bool veh_offset = g_ctx == 1 && g->cfg.method == "camera" && g->cfg.vehicle_offset_mode;
        if (veh_offset) {
            drive_vehicle_camera(inv, want, hold, dt);
            g->applied = want;             // keeps on-foot state sane when getting out
            g->prev_want = want;
        } else {
            if (hold) {
                // While the player turns, soak up our own changes instead of saving them
                // for later, so nothing jumps when they let go.
                g->applied.yaw += want.yaw - g->prev_want.yaw;
                g->applied.pitch += want.pitch - g->prev_want.pitch;
                g->resume = 0.0f;
            } else {
                g->resume = std::min(1.0f, g->resume + dt / std::max(g->cfg.resume_time_s, 0.01f));
            }
            g->prev_want = want;

            float dyaw = want.yaw - g->applied.yaw;
            float dpitch = want.pitch - g->applied.pitch;
            // Only touch the camera for changes big enough to see, so tiny eye jitter does
            // not move it every single frame.
            const bool returning = !g->active && (std::fabs(dyaw) > 0.0f || std::fabs(dpitch) > 0.0f);
            const float step = returning ? 0.0f : g->cfg.min_step_deg;
            if (!hold && (std::fabs(dyaw) >= std::max(step, 0.01f) || std::fabs(dpitch) >= std::max(step, 0.01f))) {
                // Limit the speed so a catch-up after holding is not a jump.
                // ...and fade back in gently after the player stops turning.
                const float fade = tfp::smoothstep01(g->resume);
                const float max_move = g->cfg.max_speed_deg_s * std::max(fade, 0.02f) * dt;
                dyaw = tfp::clampf(dyaw, -max_move, max_move);
                dpitch = tfp::clampf(dpitch, -max_move, max_move);
                nudge_camera(inv, dyaw, dpitch);
                g->applied.yaw += dyaw;
                g->applied.pitch += dpitch;
            }
        }

        if (g->cfg.debug_log_seconds > 0) {
            g->status_clock += dt;
            if (g->status_clock >= g->cfg.debug_log_seconds) {
                g->status_clock = 0.0;
                logf("status: %s | src=%s head(%s %.1f/%.1f age %.2fs) gaze(%s %.2f/%.2f) offset %.1f/%.1f | cam rel %.3f/%.3f | fp=%d/%d gameplay_cam=%d aim=%d | %s",
                     g->active ? "active" : g->last_reason.c_str(), s.source.c_str(),
                     head.valid ? "ok" : "--", head.yaw, head.pitch, s.head_age_s < 1e8 ? s.head_age_s : -1.0,
                     gaze.valid ? "ok" : "--", gaze.x, gaze.y, g->applied.yaw, g->applied.pitch,
                     inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_HEADING),
                     inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_PITCH),
                     inv.call<bool>(N::CAMERA::_IS_IN_FULL_FIRST_PERSON_MODE) ? 1 : 0,
                     inv.call<bool>(N::CAMERA::IS_FIRST_PERSON_CAMERA_ACTIVE, false, false, false) ? 1 : 0,
                     inv.call<bool>(N::CAMERA::IS_GAMEPLAY_CAM_RENDERING) ? 1 : 0,
                     inv.call<bool>(N::CAMERA::IS_FIRST_PERSON_AIM_CAM_ACTIVE) ? 1 : 0,
                     g->trackers.status().c_str());
            }
        }
    } catch (...) {
        // Never let exceptions cross the VISE ABI.
    }
}

} // namespace

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    try {
        const vise::Host api(host);
        if (const auto st = api.check(); st != VISE_OK) return st;
        if (g) return VISE_ERR_ALREADY_REGISTERED;
        if (!api.has_capability("script_tick")) return VISE_ERR_NOT_SUPPORTED;
        if (const auto st = vise::fill_info(info, kName, kVersion, "dedmuus"); st != VISE_OK) return st;

        g = new State();
        g->host = api;
#ifdef _WIN32
        g->dir = module_dir() + "\\tobii-first-person";
#else
        g->dir = module_dir();
#endif
        tfp::parse_config(read_or_create_config(g->dir), g->cfg);
        g->on = g->cfg.enabled;
#ifdef _WIN32
        g->log_file.open(std::filesystem::path(wpath(g->dir + "\\tobii-first-person.log")), std::ios::trunc);
#endif
        logf("Tobii First Person %s starting (activate=%s, method=%s/%s, source=%s)", kVersion,
             g->cfg.activate.c_str(), g->cfg.method.c_str(), g->cfg.camera_call.c_str(), g->cfg.tracker.source.c_str());

        g->cfg.tracker.plugin_dir = module_dir();
        g->trackers.start(g->cfg.tracker, [](const std::string& s) { log_line(s, false); });

        vise_handle_t h{};
        if (const auto st = api.register_tick(&on_tick, nullptr, &h); st != VISE_OK) {
            g->trackers.stop();
            delete g;
            g = nullptr;
            return st;
        }
        g->tick = h;
        return VISE_OK;
    } catch (...) {
        return VISE_ERR_INTERNAL;
    }
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    try {
        if (!g || g->host.get() != host) return;
        if (vise_handle_valid(g->tick)) g->host.unregister_tick(g->tick);
        g->trackers.stop();
        // Give back any offset still on the camera.
        const vise::game::NativeInvoker inv(g->host);
        if (inv.ready() && (std::fabs(g->applied.yaw) > 0.01f || std::fabs(g->applied.pitch) > 0.01f))
            nudge_camera(inv, -g->applied.yaw, -g->applied.pitch);
        logf("shut down");
        delete g;
        g = nullptr;
    } catch (...) {
    }
}

#ifdef TFP_TEST_HOOKS
// Test-only entry points (offline fake-host test; never built into the .asi).
extern "C" void tfp_test_push(float yaw, float pitch, bool gaze, float gx, float gy)
{
    if (!g) return;
    g->trackers.push_head(tfp::HeadPose{true, yaw, pitch}, "tobii");
    if (gaze) g->trackers.push_gaze(tfp::Gaze{true, gx, gy}, "tobii");
}
extern "C" float tfp_test_applied_yaw() { return g ? g->applied.yaw : 0.0f; }
#endif
