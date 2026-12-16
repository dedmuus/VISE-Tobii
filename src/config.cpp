// config.cpp -- see config.hpp.
#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace tfp {

static std::string trim(std::string s)
{
    const auto issp = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && issp(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && issp(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

static std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static bool to_bool(const std::string& v, bool def)
{
    const std::string l = lower(v);
    if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
    if (l == "0" || l == "false" || l == "no" || l == "off") return false;
    return def;
}

static float to_float(const std::string& v, float def, float lo, float hi)
{
    char* end = nullptr;
    const float f = std::strtof(v.c_str(), &end);
    if (end == v.c_str() || !std::isfinite(f)) return def;
    return clampf(f, lo, hi);
}

int parse_key(const std::string& raw)
{
    const std::string n = lower(trim(raw));
    if (n.empty() || n == "0" || n == "none" || n == "off") return 0;
    if (n.size() > 2 && n[0] == '0' && n[1] == 'x') return static_cast<int>(std::strtol(n.c_str() + 2, nullptr, 16)) & 0xFF;
    if (n[0] == 'f' && n.size() <= 3 && std::isdigit(static_cast<unsigned char>(n[1]))) {
        const int k = std::atoi(n.c_str() + 1);
        if (k >= 1 && k <= 24) return 0x70 + k - 1;
    }
    if (n.rfind("numpad", 0) == 0 && n.size() == 7 && std::isdigit(static_cast<unsigned char>(n[6]))) return 0x60 + (n[6] - '0');
    if (n.size() == 1 && std::isalnum(static_cast<unsigned char>(n[0]))) return std::toupper(static_cast<unsigned char>(n[0]));
    struct { const char* name; int vk; } named[] = {
        {"home", 0x24}, {"end", 0x23}, {"insert", 0x2D}, {"delete", 0x2E}, {"pageup", 0x21},
        {"pagedown", 0x22}, {"pause", 0x13}, {"scrolllock", 0x91}, {"capslock", 0x14},
    };
    for (const auto& k : named) if (n == k.name) return k.vk;
    return -1;   // unknown
}

void parse_config(const std::string& text, Config& c)
{
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto sc = line.find_first_of(";#");
        if (sc != std::string::npos) line.resize(sc);
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = lower(trim(line.substr(0, eq)));
        const std::string v = trim(line.substr(eq + 1));
        auto& L = c.look;
        if (k == "enabled") c.enabled = to_bool(v, c.enabled);
        else if (k == "activate") { const auto l = lower(v); if (l == "always" || l == "first_person") c.activate = l; }
        else if (k == "include_scripted_eye_cam") c.include_script_cam = to_bool(v, c.include_script_cam);
        else if (k == "in_vehicles") c.in_vehicles = to_bool(v, c.in_vehicles);
        else if (k == "pause_while_aiming") c.pause_while_aiming = to_bool(v, c.pause_while_aiming);
        else if (k == "method") { const auto l = lower(v); if (l == "camera" || l == "mouse") c.method = l; }
        else if (k == "camera_call") { const auto l = lower(v); if (l == "cut" || l == "set") c.camera_call = l; }
        else if (k == "mouse_counts_per_degree") c.mouse_counts_per_degree = to_float(v, c.mouse_counts_per_degree, 0.1f, 200.0f);
        else if (k == "only_when_game_focused") c.only_when_focused = to_bool(v, c.only_when_focused);
        else if (k == "show_hints") c.show_hints = to_bool(v, c.show_hints);
        else if (k == "toggle_key") { const int vk = parse_key(v); if (vk >= 0) c.toggle_key = vk; }
        else if (k == "recenter_key") { const int vk = parse_key(v); if (vk >= 0) c.recenter_key = vk; }
        else if (k == "turn_input_threshold") c.look_input_threshold = to_float(v, c.look_input_threshold, 0.001f, 0.9f);
        else if (k == "turn_hold_time") c.look_hold_s = to_float(v, c.look_hold_s, 0, 3);
        else if (k == "min_step") c.min_step_deg = to_float(v, c.min_step_deg, 0, 5);
        else if (k == "vehicle_method") { const auto l = lower(v); if (l == "mouse" || l == "camera") c.vehicle_method = l; }
        else if (k == "vehicle_offset_mode") c.vehicle_offset_mode = to_bool(v, c.vehicle_offset_mode);
        else if (k == "vehicle_return_time") c.vehicle_return_time_s = to_float(v, c.vehicle_return_time_s, 0.05f, 5);
        else if (k == "vehicle_input_mix") c.vehicle_input_mix = to_float(v, c.vehicle_input_mix, 0, 1);
        else if (k == "vehicle_max_yaw") c.vehicle_max_yaw = to_float(v, c.vehicle_max_yaw, 0, 170);
        else if (k == "vehicle_smoothing") c.vehicle_smoothing = to_float(v, c.vehicle_smoothing, 0.2f, 6);
        else if (k == "resume_time") c.resume_time_s = to_float(v, c.resume_time_s, 0, 5);
        else if (k == "eye_settle_time") c.look.gaze_fixation_s = to_float(v, c.look.gaze_fixation_s, 0, 1);
        else if (k == "eye_settle_area") c.look.gaze_fixation_radius = to_float(v, c.look.gaze_fixation_radius, 0.005f, 0.5f);
        else if (k == "max_speed") c.max_speed_deg_s = to_float(v, c.max_speed_deg_s, 10, 2000);
        else if (k == "debug_log_seconds") c.debug_log_seconds = static_cast<int>(to_float(v, 0, 0, 3600));
        else if (k == "look_style") { const auto l = lower(v); if (l == "starcitizen" || l == "classic") L.sc_style = l == "starcitizen"; }
        else if (k == "input_mix") L.input_mix = to_float(v, L.input_mix, 0, 1);
        else if (k == "camera_boost") L.camera_boost = to_float(v, L.camera_boost, 0, 4);
        else if (k == "camera_boost_deadzone") L.boost_deadzone = to_float(v, L.boost_deadzone, 0, 0.95f);
        else if (k == "center_stabilization") L.center_stabilization = to_float(v, L.center_stabilization, 0, 1);
        else if (k == "auto_center") L.auto_center = to_bool(v, L.auto_center);
        else if (k == "auto_center_time") L.auto_center_time_s = to_float(v, L.auto_center_time_s, 1, 300);
        else if (k == "head_tracking") L.head_enabled = to_bool(v, L.head_enabled);
        else if (k == "head_deadzone") L.head_deadzone_deg = to_float(v, L.head_deadzone_deg, 0, 20);
        else if (k == "head_range_yaw") L.head_range_yaw = to_float(v, L.head_range_yaw, 2, 90);
        else if (k == "head_range_pitch") L.head_range_pitch = to_float(v, L.head_range_pitch, 2, 90);
        else if (k == "max_yaw") L.max_yaw_deg = to_float(v, L.max_yaw_deg, 0, 170);
        else if (k == "max_pitch") L.max_pitch_deg = to_float(v, L.max_pitch_deg, 0, 80);
        else if (k == "curve") L.curve = to_float(v, L.curve, 0.2f, 4);
        else if (k == "invert_yaw") L.invert_yaw = to_bool(v, L.invert_yaw);
        else if (k == "invert_pitch") L.invert_pitch = to_bool(v, L.invert_pitch);
        else if (k == "eye_tracking") L.gaze_enabled = to_bool(v, L.gaze_enabled);
        else if (k == "eye_deadzone") L.gaze_deadzone = to_float(v, L.gaze_deadzone, 0, 0.95f);
        else if (k == "eye_max_yaw") L.gaze_max_yaw_deg = to_float(v, L.gaze_max_yaw_deg, 0, 90);
        else if (k == "eye_max_pitch") L.gaze_max_pitch_deg = to_float(v, L.gaze_max_pitch_deg, 0, 60);
        else if (k == "head_smoothing") L.head_smoothing_s = to_float(v, L.head_smoothing_s, 0, 2);
        else if (k == "eye_smoothing") L.gaze_smoothing_s = to_float(v, L.gaze_smoothing_s, 0, 3);
        else if (k == "return_time") L.return_time_s = to_float(v, L.return_time_s, 0, 3);
        else if (k == "source") { const auto l = lower(v); if (l == "auto" || l == "tobii" || l == "opentrack") c.tracker.source = l; }
        else if (k == "tobii_dll") c.tracker.tobii_dll = v;
        else if (k == "opentrack_port") c.tracker.opentrack_port = static_cast<int>(to_float(v, 4242, 1, 65535));
    }
}

const char* default_config_text()
{
    return R"(; Tobii First Person for VISE -- settings
; Changes apply while you play: save this file, or use "Tobii Look Settings"
; in the pause menu (VISE 0.5 or newer).

; ---- On / off ----------------------------------------------------------
enabled=1
; first_person = only while VISE first person is on.  always = all the time.
activate=first_person
; Also work with VISE's "Scripted Eye Cam" first-person mode.
include_scripted_eye_cam=1
in_vehicles=1
; While driving: 1 = head only, 0 = eyes only (default mostly head).
vehicle_input_mix=0.8
vehicle_max_yaw=100
; Smoothing is this many times calmer while driving.
vehicle_smoothing=1.0
; How the camera is turned in vehicles: mouse (small mouse moves, default) or camera.
vehicle_method=mouse
; After you use the stick in a car, glide back to forward + head look over this many seconds.
vehicle_return_time=1.2
; Ease the view back to centre while you aim, so shots go where the crosshair is.
pause_while_aiming=1
only_when_game_focused=1
show_hints=1

; ---- Keys ----------------------------------------------------------------
; Turn the mod on/off in game.
toggle_key=End
; "Straight ahead is here" -- press while looking at the middle of the screen.
recenter_key=Home

; ---- Look style ---------------------------------------------------------------
; starcitizen = head and eyes blended like Star Citizen's Tobii look (default)
; classic     = head look, eyes only nudge the view at the screen edges
look_style=starcitizen
; Like Star Citizen's "Input Mix": 1 = head only, 0 = eyes only, 0.5 = half each.
input_mix=0.5
; Like "Camera Boost": extra head sensitivity when your eyes and head go the same way (1 = up to double).
camera_boost=1.0
; How far from the screen centre (0..1) you must look before boost starts.
camera_boost_deadzone=0.3
; Like "Center Stabilization": 0..1, a bigger steady zone in the middle.
center_stabilization=0.4
; Like "Auto Center": slowly re-learns where "straight ahead" is.
auto_center=1
auto_center_time=20

; ---- Head tracking (turn your head, the camera turns more) ----------------
head_tracking=1
; Degrees of head turn that give the full camera turn.
head_range_yaw=25
head_range_pitch=15
; Biggest camera turn (degrees).
max_yaw=120
max_pitch=50
head_deadzone=1.0
; 1 = straight line. Higher = calmer near the middle, faster near the edge.
curve=1.4
invert_yaw=0
invert_pitch=0

; ---- Eye tracking ---------------------------------------------------------------
eye_tracking=1
; Classic style only: middle part of the screen (0..1) where your eyes do nothing,
; and how far the edge nudge turns the camera.
eye_deadzone=0.55
eye_max_yaw=15
eye_max_pitch=8

; ---- Smoothing (seconds; higher = smoother, lower = snappier) --------------
head_smoothing=0.07
; eye_smoothing is like Star Citizen's "Gaze Responsiveness" (lower = more responsive)
eye_smoothing=0.20
; Eyes must rest this long (seconds) before the view follows them. Quick glances are ignored.
eye_settle_time=0.12
; How still (0..1 of the screen) your eyes must be to count as resting.
eye_settle_area=0.06
return_time=0.35

; ---- Tracker ----------------------------------------------------------------
; auto = Tobii first, opentrack as a backup.  tobii | opentrack
source=auto
; Leave empty to search automatically, or give the full path to tobii_stream_engine.dll
tobii_dll=
; opentrack "UDP over network" output port (host 127.0.0.1)
opentrack_port=4242

; ---- Advanced -----------------------------------------------------------------
; camera = move the game camera directly.  mouse = send small mouse moves instead.
method=camera
; cut | set  (two game camera functions; try "set" if the view does not move)
camera_call=cut
mouse_counts_per_degree=8
; While you turn with the stick or mouse, the mod pauses so your turn always works.
; It waits this many seconds after you stop turning.
turn_hold_time=0.25
; After that, head and eye look fades back in over this many seconds.
resume_time=0.8
turn_input_threshold=0.02
; Ignore camera changes smaller than this (degrees). Stops tiny eye jitter.
min_step=0.25
; Fastest the mod turns the camera (degrees per second).
max_speed=360
; Write a status line to the log every N seconds (0 = off). Handy when reporting a problem.
debug_log_seconds=0
)";
}

} // namespace tfp
