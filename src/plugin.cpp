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
#include "pad_input.hpp"
#include "settings_menu.hpp"
#include "look_math.hpp"
#include "trackers.hpp"

#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>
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
constexpr const char* kVersion = "0.4.2-test";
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

void send_mouse_counts(long mx, long my)
{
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
enum { VK_UP = 0x26, VK_DOWN = 0x28, VK_LEFT = 0x25, VK_RIGHT = 0x27, VK_RETURN = 0x0D, VK_SPACE = 0x20, VK_ESCAPE = 0x1B, VK_BACK = 0x08 };
bool game_focused() { return true; }
#ifdef TFP_TEST_HOOKS
void (*g_test_mouse)(long, long) = nullptr;
void send_mouse_counts(long mx, long my) { if (g_test_mouse) g_test_mouse(mx, my); }
#else
void send_mouse_counts(long, long) {}
#endif
#endif

// Moves the mouse by (dx, dy) degrees using counts-per-degree cx / cy (sign included).
void send_mouse_deg(float dx_deg, float dy_deg, float cx, float cy)
{
    g->mouse_acc_x += dx_deg * cx;
    g->mouse_acc_y += dy_deg * cy;
    const long mx = static_cast<long>(g->mouse_acc_x);
    const long my = static_cast<long>(g->mouse_acc_y);
    if (mx == 0 && my == 0) return;
    g->mouse_acc_x -= static_cast<float>(mx);
    g->mouse_acc_y -= static_cast<float>(my);
    send_mouse_counts(mx, my);
}

void send_mouse(float dx_deg, float dy_deg)
{
    // Positive yaw = left, so turning right means moving the mouse right (+x).
    send_mouse_deg(dx_deg, dy_deg, -g->cfg.mouse_counts_per_degree, -g->cfg.mouse_counts_per_degree);
}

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
enum class VehMode { Settle, Probe, Add, Absolute, Unknown, Cooldown, Mouse };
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
    // mouse mode: counts per degree (sign included), learned from how the camera moves
    float cx = 0.0f, cy = 0.0f;
    float prev_h = 0.0f, prev_p = 0.0f;
    float sent_y = 0.0f, seen_y = 0.0f, sent_p = 0.0f, seen_p = 0.0f, cal_t = 0.0f;
    int dead = 0;
    float last_dyaw = 0.0f, player_hold = 0.0f;
    int quiet_frames = 100;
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
    case VehMode::Mouse: return "mouse";
    }
    return "?";
}

void vehicle_reset(const vise::game::NativeInvoker&)
{
    const float cx = g_vc.cx, cy = g_vc.cy;   // keep the learned mouse speed between cars
    g_vc = VehicleCam{};
    g_vc.cx = cx;
    g_vc.cy = cy;
}
int g_tune_logs = 0;

float cam_h_deg(const vise::game::NativeInvoker& inv) { return inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_HEADING) / kDegToRad; }
float cam_p_deg(const vise::game::NativeInvoker& inv) { return inv.call<float>(N::CAMERA::GET_GAMEPLAY_CAM_RELATIVE_PITCH) / kDegToRad; }

void vehicle_stage(VehMode m)
{
    g_vc.mode = m;
    g_vc.since = 0.0;
}

void vehicle_mouse(const vise::game::NativeInvoker& inv, const tfp::Offset& want, float dt, float h, float p)
{
    // Closed loop: the camera should sit at base + your head look, where base is
    // wherever you (or the stick) left it. We steer toward that with small mouse
    // moves, so a wrong mouse speed only changes how fast we get there, never where.
    auto& v = g_vc;
    const float moved_h = tfp::wrap180(h - v.prev_h), moved_p = p - v.prev_p;
    v.prev_h = h;
    v.prev_p = p;
    // Are YOU turning the camera? Our own mouse moves also show up as look input,
    // so: look input counts only when we have not just moved the mouse, and a camera
    // move much bigger (or the other way) than ours also means the stick/mouse.
    const bool idle_us = v.quiet_frames >= 3;
    const float ours = std::fabs(v.last_dyaw);
    const bool same_way = moved_h * v.last_dyaw > 0.0f;
    const bool player = (idle_us && player_look_input(inv) > g->cfg.look_input_threshold) ||
                        (!same_way && std::fabs(moved_h) > 1.0f + ours) ||
                        std::fabs(moved_h) > 2.0f + 5.0f * ours;
    v.player_hold = player ? g->cfg.look_hold_s : std::max(0.0f, v.player_hold - dt);
    const bool hold = v.player_hold > 0.0f;
    v.last_dyaw = 0.0f;
    ++v.quiet_frames;
    if (hold || !game_focused() || v.resume < 0.0f) {
        // Your stick turns the camera: that becomes the new base. Nothing jumps after.
        v.applied_yaw = tfp::wrap180(h - want.yaw);     // base heading
        v.applied_pitch = p - want.pitch;                // base pitch
        v.resume = hold ? 0.0f : std::max(v.resume, 0.0f);
        v.sent_y = v.seen_y = v.sent_p = v.seen_p = v.cal_t = 0.0f;
        return;
    }
    v.seen_y += moved_h;
    v.seen_p += moved_p;
    v.resume = std::min(1.0f, v.resume + dt / std::max(g->cfg.vehicle_return_time_s, 0.05f));
    const float lim = g->cfg.vehicle_max_yaw + 10.0f;
    const float target_h = tfp::clampf(tfp::wrap180(v.applied_yaw + want.yaw), -lim, lim);
    const float target_p = tfp::clampf(v.applied_pitch + want.pitch, -60.0f, 60.0f);
    float dyaw = tfp::wrap180(target_h - h);
    float dpitch = target_p - p;
    if (std::fabs(dyaw) < 0.3f) dyaw = 0.0f;            // close enough: don't twitch
    if (std::fabs(dpitch) < 0.3f) dpitch = 0.0f;
    const float fade = tfp::smoothstep01(v.resume);
    const float max_move = g->cfg.max_speed_deg_s * 0.5f * std::max(fade, 0.03f) * dt;
    dyaw = tfp::clampf(dyaw * 0.35f, -max_move, max_move);
    dpitch = tfp::clampf(dpitch * 0.35f, -max_move, max_move);
    if (dyaw != 0.0f || dpitch != 0.0f) {
        send_mouse_deg(dyaw, dpitch, v.cx, v.cy);
        v.last_dyaw = dyaw;
        v.quiet_frames = 0;
        v.sent_y += dyaw;
        v.sent_p += dpitch;
    }
    // Learn how far one mouse count turns this camera (and which way).
    v.cal_t += dt;
    if (v.cal_t < 0.5f) return;
    const auto learn = [](float sent, float seen, float& c, const char* axis) {
        if (std::fabs(sent) < 8.0f) return 0;            // only big moves: the car's own swing is noise
        const float r = seen / sent;                     // 1 = just right
        if (r < -0.4f) { c = -c; logf("vehicle: mouse %s was backwards, flipped", axis); return 1; }
        if (std::fabs(r) < 0.03f) return -1;            // camera did not move
        const float k = tfp::clampf(1.0f / r, 0.5f, 3.0f);
        c = (c < 0 ? -1.0f : 1.0f) * tfp::clampf(std::fabs(c) * k, 0.5f, 400.0f);
        return 1;
    };
    const int ry = learn(v.sent_y, v.seen_y, v.cx, "left/right");
    learn(v.sent_p, v.seen_p, v.cy, "up/down");
    if (ry == -1 && ++v.dead >= 6) {
        logf("vehicle: mouse moves do not turn this camera; leaving it alone in this vehicle");
        show_hint("Can't steer this car's camera");
        vehicle_stage(VehMode::Unknown);
    } else if (ry == 1) {
        v.dead = 0;
    }
    if (ry != 0 && ++g_tune_logs <= 30) logf("vehicle: mouse tuned: %.1f / %.1f counts per degree (sent %.1f, camera moved %.1f)", std::fabs(v.cx), std::fabs(v.cy), v.sent_y, v.seen_y);
    v.sent_y = v.seen_y = v.sent_p = v.seen_p = v.cal_t = 0.0f;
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
            if (g->cfg.vehicle_method == "mouse") {
                // In cars the game's camera setter does not do what it says (logs:
                // writing "2 degrees" twice moved the camera 10 degrees each time,
                // either way). So we turn it like a player would: small mouse moves,
                // stacked on top of your stick.
                if (g_vc.cx == 0.0f) { g_vc.cx = -g->cfg.mouse_counts_per_degree; g_vc.cy = -g->cfg.mouse_counts_per_degree; }
                g_vc.prev_h = h; g_vc.prev_p = p;
                g_vc.resume = -1.0f;                 // first tick: base = where the camera is now
                logf("vehicle: steering with mouse moves (%.1f counts per degree)", -g_vc.cx);
                vehicle_stage(VehMode::Mouse);
                return;
            }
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
    case VehMode::Mouse:
        vehicle_mouse(inv, want, dt, h, p);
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

// ---- In-game settings page ------------------------------------------------
// A "Tobii Look Settings" row in the pause menu (VISE pause_menu API, VISE 0.5+).
// Selecting it opens our own panel on top of the pause menu (drawn with the VISE
// overlay). Changes are written to tobii-first-person.ini at once and take effect
// right away -- no restart. Editing the .ini by hand while playing also applies.
//
// This plugin is built against the VISE 0.4 SDK (ABI 1.1) so it loads on older
// runners too; the newer host functions are looked up by offset only when the
// host says it has them (same layout as VISE 0.6.2's vise.h).
namespace hostx {
struct PauseCommand { uint32_t size, kind; uint64_t event_rva; void* router; void* event; };
struct PauseEntry {
    uint32_t size, flags;
    vise_str_view_t label;
    int32_t (VISE_CALL* on_select)(void*, vise_handle_t);
    int32_t (VISE_CALL* on_command)(void*, vise_handle_t, const PauseCommand*);
    void* user;
};
struct PauseOps {
    vise_status_t (VISE_CALL* add)(void*, const PauseEntry*, vise_handle_t*);
    vise_status_t (VISE_CALL* remove)(void*, vise_handle_t);
    vise_status_t (VISE_CALL* set_active)(void*, vise_handle_t, int32_t);
    vise_status_t (VISE_CALL* restore)(void*, vise_handle_t);
};
struct DrawApi {
    uint32_t size;
    void* ctx;
    float viewport_width, viewport_height;
    void (VISE_CALL* rect)(void*, float, float, float, float, float, float, float, float, float);
    void (VISE_CALL* rect_outline)(void*, float, float, float, float, float, float, float, float, float, float);
    void (VISE_CALL* line)(void*, float, float, float, float, float, float, float, float, float);
    void (VISE_CALL* text)(void*, float, float, vise_str_view_t, float, float, float, float, float, int32_t);
    void (VISE_CALL* measure)(void*, vise_str_view_t, float, float*, float*);
};
using HudFn = void(VISE_CALL*)(void*, const DrawApi*);
struct HudOps {
    vise_status_t (VISE_CALL* add)(void*, HudFn, void*, vise_handle_t*);
    vise_status_t (VISE_CALL* remove)(void*, vise_handle_t);
};
constexpr size_t kHudOffset = 152;     // register_hud (ABI 1.4)
constexpr size_t kPauseOffset = 184;   // register_pause_entry (ABI 1.5)
static_assert(sizeof(PauseCommand) == 32 && sizeof(PauseEntry) == 48 && sizeof(PauseOps) == 32);
static_assert(offsetof(DrawApi, text) == 48);
constexpr uint32_t kBackEvent = 0x790812E7;   // game UI "back" command (GTA VI 1.0.2.1)

template <class T>
bool read_ops(const vise_host_api_v1* h, size_t offset, int minor, T& out)
{
    if (!h || h->abi_major != 1 || h->abi_minor < minor || h->size < offset + sizeof(T)) return false;
    std::memcpy(&out, reinterpret_cast<const unsigned char*>(h) + offset, sizeof(T));
    return true;
}
} // namespace hostx

struct SettingsMenu {
    bool have_pause = false, have_hud = false;
    bool pending_register = false;
    hostx::PauseOps pause{};
    hostx::HudOps hud{};
    vise_handle_t entry{}, hud_handle{};
    std::atomic<bool> open{false};
    std::atomic<int> accept_req{0}, back_req{0};
    std::atomic<bool> open_req{false};
    tfp::MenuCursor cursor;
    tfp::PadReader pads;
    tfp::MenuButtons prev{};
    float repeat = 0.0f;
    double last_accept = -10.0;
    double clock = 0.0;
    bool hotkey_down = false;
    double own_back_at = -1.0;            // our own Back press, waiting for the game's Back
    // what the overlay draws (copied under the lock)
    std::mutex mu;
    bool show = false;
    std::vector<std::pair<std::string, std::string>> rows;
    int selected = 0;
    std::string help, note;
    double note_until = 0.0;
    // ini
    std::string ini_text;
    int64_t ini_stamp = 0;
    double watch_clock = 0.0;
};
SettingsMenu* g_menu = nullptr;

std::string ini_path() {
#ifdef _WIN32
    return g->dir + "\\tobii-first-person.ini";
#else
    return g->dir + "/tobii-first-person.ini";
#endif
}

int64_t ini_file_stamp()
{
    std::error_code ec;
#ifdef _WIN32
    const auto t = std::filesystem::last_write_time(std::filesystem::path(wpath(ini_path())), ec);
#else
    const auto t = std::filesystem::last_write_time(std::filesystem::path(ini_path()), ec);
#endif
    if (ec) return 0;
    return static_cast<int64_t>(t.time_since_epoch().count());
}

bool save_ini(const std::string& text)
{
#ifdef _WIN32
    std::ofstream out(std::filesystem::path(wpath(ini_path())), std::ios::binary | std::ios::trunc);
#else
    std::ofstream out(ini_path(), std::ios::binary | std::ios::trunc);
#endif
    if (!out) return false;
    out << text;
    out.close();
    if (g_menu) g_menu->ini_stamp = ini_file_stamp();
    return true;
}

// Use new INI text live: everything but the tracker connection (needs a restart).
void apply_ini_text(const std::string& text, bool from_file)
{
    tfp::Config c{};
    tfp::parse_config(text, c);
    c.tracker = g->cfg.tracker;
    const bool enabled_changed = c.enabled != g->cfg.enabled;
    g->cfg = c;
    if (enabled_changed || from_file) g->on = c.enabled;
    if (g_menu) g_menu->ini_text = text;
}

void menu_note(const std::string& s)
{
    std::lock_guard<std::mutex> lk(g_menu->mu);
    g_menu->note = s;
    g_menu->note_until = g_menu->clock + 2.5;
}

void menu_publish()
{
    auto& m = *g_menu;
    tfp::Config shown = g->cfg;
    shown.enabled = g->on && g->cfg.enabled;
    const auto& rs = tfp::menu_rows();
    std::lock_guard<std::mutex> lk(m.mu);
    m.show = m.open;
    m.rows.clear();
    for (const auto& r : rs) m.rows.emplace_back(r.label, tfp::row_value(r, shown));
    m.selected = m.cursor.index;
    m.help = rs[static_cast<size_t>(m.cursor.index)].help;
    if (m.clock > m.note_until) m.note.clear();
}

void menu_change(int dir, bool accept)
{
    auto& m = *g_menu;
    const auto& r = tfp::menu_rows()[static_cast<size_t>(m.cursor.index)];
    if (r.kind == tfp::RowKind::Action) {
        if (!accept) return;
        if (std::string(r.label) == "Recentre now") {
            start_recenter();
            logf("menu: recentre");
            menu_note("Recentring: look at the middle of the screen");
        } else {
            std::string text = tfp::default_config_text();
            apply_ini_text(text, false);
            g->on = true;
            menu_note(save_ini(text) ? "All settings back to default" : "Could not save the .ini file");
            logf("menu: reset to defaults");
        }
        return;
    }
    if (accept && r.kind == tfp::RowKind::Number) return;   // numbers change with left / right
    tfp::Config cur = g->cfg;
    cur.enabled = g->on && g->cfg.enabled;
    std::string text = m.ini_text;
    if (!tfp::row_step(r, cur, accept ? 1 : dir, text)) return;
    apply_ini_text(text, false);
    if (std::string(r.key) == "enabled") g->on = g->cfg.enabled;
    if (!save_ini(text)) menu_note("Could not save the .ini file");
    logf("menu: %s = %s", r.key, tfp::get_ini_value(text, r.key).c_str());
}

int32_t VISE_CALL menu_on_select(void*, vise_handle_t h)
{
    if (!g_menu || h.id != g_menu->entry.id || h.generation != g_menu->entry.generation) return 0;
    g_menu->open_req = true;
    return 1;
}

int32_t VISE_CALL menu_on_command(void*, vise_handle_t h, const hostx::PauseCommand* c)
{
    if (!g_menu || !g_menu->open || h.id != g_menu->entry.id || !c || c->size < sizeof(hostx::PauseCommand)) return 0;
    if (c->kind == 1) { ++g_menu->accept_req; return 1; }
    if (c->event) {
        // The game's UI command: first virtual function answers "are you this kind?".
        using IsA = uint8_t(VISE_CALL*)(void*, const uint32_t*);
        const IsA is_a = *reinterpret_cast<IsA const*>(*reinterpret_cast<void* const*>(c->event));
        if (is_a && is_a(c->event, &hostx::kBackEvent)) ++g_menu->back_req;
    }
    return 1;   // while our page is open, the game's menu behind it stays still
}

void VISE_CALL menu_on_hud(void*, const hostx::DrawApi* d)
{
    try {
        if (!g_menu || !d || d->size < sizeof(hostx::DrawApi) || !d->rect || !d->text) return;
        auto& m = *g_menu;
        std::unique_lock<std::mutex> lk(m.mu, std::try_to_lock);
        if (!lk.owns_lock() || !m.show) return;
        const float W = d->viewport_width, H = d->viewport_height;
        const float s = std::max(0.75f, H / 1080.0f);           // scale with the screen
        float base_w = 0.0f, base_h = 0.0f;                      // font size in pixels at scale 1
        if (d->measure) d->measure(d->ctx, vise_str_view_t{"Ag", 2}, 1.0f, &base_w, &base_h);
        const float fs = (24.0f * s) / (base_h > 1.0f ? base_h : 13.0f);   // big, easy-to-read text
        const float row_h = 34.0f * s;
        const float pw = 760.0f * s;
        const float ph = row_h * static_cast<float>(m.rows.size()) + 200.0f * s;
        const float px = W - pw - 60.0f * s, py = std::max(20.0f * s, (H - ph) * 0.5f);
        const auto txt = [&](float x, float y, const std::string& t, float scale, float r, float gg, float b, int align) {
            d->text(d->ctx, x, y, vise_str_view_t{t.data(), t.size()}, scale, r, gg, b, 1.0f, align);
        };
        d->rect(d->ctx, px, py, pw, ph, 0.05f, 0.06f, 0.08f, 0.94f, 10.0f * s);
        d->rect(d->ctx, px, py, pw, 6.0f * s, 0.30f, 0.85f, 0.75f, 1.0f, 3.0f * s);
        txt(px + 28 * s, py + 22 * s, "TOBII LOOK SETTINGS", fs * 1.2f, 1, 1, 1, 0);
        float y = py + 76 * s;
        for (size_t i = 0; i < m.rows.size(); ++i) {
            const bool sel = static_cast<int>(i) == m.selected;
            if (sel) d->rect(d->ctx, px + 14 * s, y - 4 * s, pw - 28 * s, row_h, 0.30f, 0.85f, 0.75f, 0.22f, 6.0f * s);
            const float c = sel ? 1.0f : 0.85f;
            txt(px + 30 * s, y, m.rows[i].first, fs, c, c, c, 0);
            if (!m.rows[i].second.empty()) {
                const std::string v = sel ? "<  " + m.rows[i].second + "  >" : m.rows[i].second;
                txt(px + pw - 30 * s, y, v, fs, sel ? 0.45f : 0.75f, sel ? 1.0f : 0.9f, sel ? 0.85f : 0.85f, 2);
            }
            y += row_h;
        }
        y += 10 * s;
        d->rect(d->ctx, px + 20 * s, y, pw - 40 * s, 2.0f * s, 1, 1, 1, 0.15f, 0);
        y += 14 * s;
        txt(px + 30 * s, y, m.note.empty() ? m.help : m.note, fs * 0.9f, m.note.empty() ? 0.85f : 0.45f, m.note.empty() ? 0.85f : 1.0f, m.note.empty() ? 0.85f : 0.85f, 0);
        y += 44 * s;
        txt(px + 30 * s, y, "Up / Down: choose     Left / Right: change     Back: close", fs * 0.8f, 0.6f, 0.65f, 0.7f, 0);
        y += 32 * s;
        txt(px + 30 * s, y, "Changes work right away and are saved.", fs * 0.8f, 0.6f, 0.65f, 0.7f, 0);
    } catch (...) {
    }
}

void menu_init(const vise_host_api_v1* host)
{
    g_menu = new SettingsMenu();
    auto& m = *g_menu;
    const vise::Host api(host);
    m.have_hud = hostx::read_ops(host, hostx::kHudOffset, 4, m.hud) && m.hud.add && m.hud.remove && api.has_capability("overlay_draw");
    m.have_pause = m.have_hud && hostx::read_ops(host, hostx::kPauseOffset, 5, m.pause) && m.pause.add && m.pause.remove &&
                   m.pause.set_active && m.pause.restore && api.has_capability("pause_menu");
    if (m.have_hud && m.hud.add(host->ctx, &menu_on_hud, nullptr, &m.hud_handle) != VISE_OK) m.have_hud = m.have_pause = false;
    // Like the radio mod: add the pause row on the first script tick, not during load.
    m.pending_register = m.have_pause;
    m.ini_stamp = ini_file_stamp();
    if (!m.have_hud) logf("settings page: this VISE has no overlay drawing; edit tobii-first-person.ini instead (changes apply while playing)");
    else if (!m.have_pause) logf("settings page: no pause menu support in this VISE; open it with the menu key (%s)", "PageUp");
}

void menu_close(bool restore_focus)
{
    auto& m = *g_menu;
    if (!m.open) return;
    m.open = false;
    m.pads.stop();
    if (m.have_pause && vise_handle_valid(m.entry)) {
        if (!restore_focus || m.pause.restore(g->host.get()->ctx, m.entry) != VISE_OK)
            m.pause.set_active(g->host.get()->ctx, m.entry, 0);
    }
    menu_publish();
    logf("settings page closed");
}

// Runs every script tick, also while paused.
void menu_tick(float dt, bool paused, bool focused)
{
    if (!g_menu) return;
    auto& m = *g_menu;
    m.clock += dt;
    void* ctx = g->host.get()->ctx;

    if (m.pending_register) {
        m.pending_register = false;
        static constexpr char label[] = "Tobii Look Settings";
        const hostx::PauseEntry e{sizeof(hostx::PauseEntry), 0, {label, sizeof(label) - 1}, &menu_on_select, &menu_on_command, nullptr};
        if (m.pause.add(ctx, &e, &m.entry) == VISE_OK && m.entry.id) logf("settings page: added \"Tobii Look Settings\" to the pause menu");
        else { m.have_pause = false; logf("settings page: could not add a pause menu row; use the menu key (PageUp)"); }
    }

    // Hand edits to the .ini apply while playing.
    m.watch_clock += dt;
    if (m.watch_clock > 1.0) {
        m.watch_clock = 0.0;
        const int64_t st = ini_file_stamp();
        if (st && st != m.ini_stamp) {
            m.ini_stamp = st;
            apply_ini_text(read_or_create_config(g->dir), true);
            logf("settings: .ini changed, applied");
            show_hint("Settings applied");
        }
    }

    // Open: from the pause menu row, or the menu key (if no pause row).
    const bool hk = focused && !m.have_pause && m.have_hud && key_down(0x21);   // PageUp
    if (hk && !m.hotkey_down) { if (m.open) menu_close(false); else m.open_req = true; }
    m.hotkey_down = hk;
    if (m.open_req.exchange(false) && !m.open) {
        if (m.have_pause) m.pause.set_active(ctx, m.entry, 1);
        m.open = true;
        m.accept_req = 0;
        m.back_req = 0;
        m.prev = {};
        m.prev.accept = m.prev.back = true;
        m.own_back_at = -1.0;
        m.pads.start();
        logf("settings page opened");
    }
    if (!m.open) { if (m.show) menu_publish(); return; }
    if (m.have_pause && !paused) { menu_close(false); return; }   // game unpaused under us

    // Buttons: keyboard + pads (edges), with hold-to-repeat for up/down/left/right.
    tfp::MenuButtons b = m.pads.poll();
    if (focused) {
        b.up |= key_down(VK_UP) || key_down('W');
        b.down |= key_down(VK_DOWN) || key_down('S');
        b.left |= key_down(VK_LEFT) || key_down('A');
        b.right |= key_down(VK_RIGHT) || key_down('D');
        b.accept |= key_down(VK_RETURN) || key_down(VK_SPACE);
        b.back |= key_down(VK_ESCAPE) || key_down(VK_BACK);
    }
    const auto edge = [&](bool now, bool before) { return now && !before; };
    int vert = 0, horiz = 0;
    if (edge(b.up, m.prev.up)) vert = -1;
    if (edge(b.down, m.prev.down)) vert = 1;
    if (edge(b.left, m.prev.left)) horiz = -1;
    if (edge(b.right, m.prev.right)) horiz = 1;
    const bool held = b.up || b.down || b.left || b.right;
    if (vert || horiz) m.repeat = 0.40f;
    else if (held) {
        m.repeat -= dt;
        if (m.repeat <= 0.0f) {
            m.repeat = 0.09f;
            vert = b.up ? -1 : b.down ? 1 : 0;
            horiz = vert ? 0 : (b.left ? -1 : b.right ? 1 : 0);
        }
    }
    bool accept = edge(b.accept, m.prev.accept);
    bool back = edge(b.back, m.prev.back);
    m.prev = b;
    if (m.accept_req.exchange(0) > 0) accept = true;
    if (accept) {
        if (m.clock - m.last_accept < 0.25) accept = false;   // same press seen twice
        else m.last_accept = m.clock;
    }

    // Back: the game's own Back command closes at once. A Back key or button we saw
    // ourselves closes only if the game's command does not come (so one press never
    // closes both our page and the pause menu).
    if (back && !m.have_pause) { menu_close(false); return; }
    if (m.back_req.exchange(0) > 0) { menu_close(true); return; }
    if (back && m.own_back_at < 0.0) m.own_back_at = m.clock;
    if (m.own_back_at >= 0.0 && m.clock - m.own_back_at > 0.3) { m.own_back_at = -1.0; menu_close(true); return; }
    const int n = static_cast<int>(tfp::menu_rows().size());
    if (vert) m.cursor.move(vert, n);
    if (horiz) menu_change(horiz, false);
    else if (accept) menu_change(1, true);
    menu_publish();
}

void menu_shutdown()
{
    if (!g_menu) return;
    g_menu->pads.stop();
    if (g_menu->have_hud && vise_handle_valid(g_menu->hud_handle)) g_menu->hud.remove(g->host.get()->ctx, g_menu->hud_handle);
    if (g_menu->have_pause && vise_handle_valid(g_menu->entry)) g_menu->pause.remove(g->host.get()->ctx, g_menu->entry);
    delete g_menu;
    g_menu = nullptr;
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
        menu_tick(dt, paused, focused);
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
        menu_init(host);
        if (g_menu) g_menu->ini_text = read_or_create_config(g->dir);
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
        menu_shutdown();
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
extern "C" void tfp_test_set_mouse(void (*fn)(long, long)) { g_test_mouse = fn; }
#endif
