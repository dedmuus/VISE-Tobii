// settings_menu.cpp -- see settings_menu.hpp.
#include "settings_menu.hpp"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace tfp {

const std::vector<MenuRow>& menu_rows()
{
    static const std::vector<MenuRow> rows = {
        {"Look-around", "enabled", RowKind::Toggle, 0, 0, 0, "Turns the whole mod on or off (same as the End key).", {}, {}},
        {"Look style", "look_style", RowKind::Choice, 0, 0, 0, "Star Citizen: head and eyes blended. Classic: head look, eyes only at the screen edges.",
         {"starcitizen", "classic"}, {"Star Citizen", "Classic"}},
        {"Head tracking", "head_tracking", RowKind::Toggle, 0, 0, 0, "Turn your head to turn the camera.", {}, {}},
        {"Eye tracking", "eye_tracking", RowKind::Toggle, 0, 0, 0, "Where you look moves the camera.", {}, {}},
        {"Head vs eyes", "input_mix", RowKind::Number, 0, 1, 0.05f, "1 = head only. 0 = eyes only. 0.5 = half each.", {}, {}},
        {"Camera boost", "camera_boost", RowKind::Number, 0, 3, 0.1f, "Extra turn when your head and eyes go the same way.", {}, {}},
        {"Steady middle", "center_stabilization", RowKind::Number, 0, 1, 0.05f, "Bigger = a calmer zone when you look straight ahead.", {}, {}},
        {"Look left / right", "max_yaw", RowKind::Number, 30, 170, 5, "How far the camera can turn to the side (degrees).", {}, {}},
        {"Look up / down", "max_pitch", RowKind::Number, 10, 80, 5, "How far the camera can tilt (degrees).", {}, {}},
        {"Head smoothing", "head_smoothing", RowKind::Number, 0, 0.5f, 0.01f, "Higher = smoother, lower = snappier.", {}, {}},
        {"Eye smoothing", "eye_smoothing", RowKind::Number, 0, 1, 0.05f, "Higher = smoother, lower = more responsive.", {}, {}},
        {"Eye settle time", "eye_settle_time", RowKind::Number, 0, 0.5f, 0.02f, "Eyes must rest this long (seconds) before the view follows.", {}, {}},
        {"Auto centre", "auto_center", RowKind::Toggle, 0, 0, 0, "Slowly re-learns where straight ahead is.", {}, {}},
        {"Fade-in after stick", "resume_time", RowKind::Number, 0, 3, 0.1f, "Seconds to blend back in after you use the stick or mouse.", {}, {}},
        {"Work in vehicles", "in_vehicles", RowKind::Toggle, 0, 0, 0, "Look around while driving.", {}, {}},
        {"Driving: head vs eyes", "vehicle_input_mix", RowKind::Number, 0, 1, 0.05f, "In vehicles. 1 = head only, 0 = eyes only.", {}, {}},
        {"Driving: look left / right", "vehicle_max_yaw", RowKind::Number, 30, 160, 5, "In vehicles: how far the camera can turn (degrees).", {}, {}},
        {"Driving: smoothing", "vehicle_smoothing", RowKind::Number, 0.5f, 5, 0.25f, "In vehicles, smoothing is this many times calmer.", {}, {}},
        {"Ease off while aiming", "pause_while_aiming", RowKind::Toggle, 0, 0, 0, "Shots go where the crosshair is.", {}, {}},
        {"Show hints", "show_hints", RowKind::Toggle, 0, 0, 0, "Small on-screen messages (On / Off / Recentred).", {}, {}},
        {"Recentre now", "", RowKind::Action, 0, 0, 0, "Look at the middle of the screen, then press to set straight ahead.", {}, {}},
        {"Reset all to defaults", "", RowKind::Action, 0, 0, 0, "Puts every setting back to how it came.", {}, {}},
    };
    return rows;
}

namespace {

bool cfg_bool(const std::string& k, const Config& c)
{
    if (k == "enabled") return c.enabled;
    if (k == "head_tracking") return c.look.head_enabled;
    if (k == "eye_tracking") return c.look.gaze_enabled;
    if (k == "auto_center") return c.look.auto_center;
    if (k == "in_vehicles") return c.in_vehicles;
    if (k == "pause_while_aiming") return c.pause_while_aiming;
    if (k == "show_hints") return c.show_hints;
    return false;
}

float cfg_number(const std::string& k, const Config& c)
{
    if (k == "input_mix") return c.look.input_mix;
    if (k == "camera_boost") return c.look.camera_boost;
    if (k == "center_stabilization") return c.look.center_stabilization;
    if (k == "max_yaw") return c.look.max_yaw_deg;
    if (k == "max_pitch") return c.look.max_pitch_deg;
    if (k == "head_smoothing") return c.look.head_smoothing_s;
    if (k == "eye_smoothing") return c.look.gaze_smoothing_s;
    if (k == "eye_settle_time") return c.look.gaze_fixation_s;
    if (k == "resume_time") return c.resume_time_s;
    if (k == "vehicle_input_mix") return c.vehicle_input_mix;
    if (k == "vehicle_max_yaw") return c.vehicle_max_yaw;
    if (k == "vehicle_smoothing") return c.vehicle_smoothing;
    return 0.0f;
}

std::string cfg_choice(const std::string& k, const Config& c)
{
    if (k == "look_style") return c.look.sc_style ? "starcitizen" : "classic";
    return {};
}

std::string fmt_number(float v, float step)
{
    char b[32];
    if (step >= 1.0f) std::snprintf(b, sizeof b, "%.0f", v);
    else if (step >= 0.1f - 1e-6f && std::fabs(step * 10 - std::round(step * 10)) < 1e-4f) std::snprintf(b, sizeof b, "%.1f", v);
    else std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

// Position of the "key=" line, or npos.
size_t find_key_line(const std::string& text, const std::string& key, size_t* line_end)
{
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        const auto eq = line.find('=');
        const auto cm = line.find_first_of(";#");
        if (eq != std::string::npos && (cm == std::string::npos || cm > eq)) {
            std::string k = trim(line.substr(0, eq));
            for (auto& ch : k) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (k == key) { if (line_end) *line_end = end; return pos; }
        }
        if (end == text.size()) break;
        pos = end + 1;
    }
    return std::string::npos;
}

} // namespace

std::string row_value(const MenuRow& r, const Config& c)
{
    switch (r.kind) {
    case RowKind::Toggle: return cfg_bool(r.key, c) ? "On" : "Off";
    case RowKind::Number: return fmt_number(cfg_number(r.key, c), r.step);
    case RowKind::Choice: {
        const std::string v = cfg_choice(r.key, c);
        for (size_t i = 0; i < r.choices.size(); ++i)
            if (r.choices[i] == v) return r.names[i];
        return v;
    }
    case RowKind::Action: return {};
    }
    return {};
}

bool row_step(const MenuRow& r, const Config& c, int dir, std::string& ini)
{
    switch (r.kind) {
    case RowKind::Toggle:
        set_ini_value(ini, r.key, cfg_bool(r.key, c) ? "0" : "1");
        return true;
    case RowKind::Number: {
        const float now = cfg_number(r.key, c);
        // Snap to the step grid so values stay tidy.
        float v = std::round((now + dir * r.step) / r.step) * r.step;
        v = std::fmax(r.lo, std::fmin(r.hi, v));
        if (std::fabs(v - now) < r.step * 0.01f) return false;
        set_ini_value(ini, r.key, fmt_number(v, r.step));
        return true;
    }
    case RowKind::Choice: {
        if (r.choices.empty()) return false;
        const std::string v = cfg_choice(r.key, c);
        size_t i = 0;
        while (i < r.choices.size() && r.choices[i] != v) ++i;
        const int n = static_cast<int>(r.choices.size());
        const int next = ((static_cast<int>(i % r.choices.size()) + dir) % n + n) % n;
        set_ini_value(ini, r.key, r.choices[static_cast<size_t>(next)]);
        return true;
    }
    case RowKind::Action: return false;
    }
    return false;
}

void set_ini_value(std::string& text, const std::string& key, const std::string& value)
{
    size_t end = 0;
    const size_t pos = find_key_line(text, key, &end);
    if (pos == std::string::npos) {
        if (!text.empty() && text.back() != '\n') text += (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
        text += key + "=" + value + ((text.find("\r\n") != std::string::npos) ? "\r\n" : "\n");
        return;
    }
    const bool cr = end > pos && text[end - 1] == '\r';
    text.replace(pos, end - pos, key + "=" + value + (cr ? "\r" : ""));
}

std::string get_ini_value(const std::string& text, const std::string& key)
{
    size_t end = 0;
    const size_t pos = find_key_line(text, key, &end);
    if (pos == std::string::npos) return {};
    const std::string line = text.substr(pos, end - pos);
    std::string v = line.substr(line.find('=') + 1);
    const auto cm = v.find_first_of(";#");
    if (cm != std::string::npos) v.resize(cm);
    return trim(v);
}

} // namespace tfp
