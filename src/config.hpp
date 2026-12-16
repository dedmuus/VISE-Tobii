// config.hpp -- tobii-first-person.ini reading (plain key=value, ; comments).
#pragma once

#include "look_math.hpp"
#include "trackers.hpp"

#include <string>

namespace tfp {

struct Config {
    bool enabled = true;                 // master switch (toggle key flips it in game)
    std::string activate = "first_person";   // first_person | always
    bool include_script_cam = true;      // count VISE's "Scripted Eye Cam" first person too
    bool in_vehicles = true;
    bool pause_while_aiming = true;
    std::string method = "camera";       // camera | mouse
    std::string camera_call = "cut";     // cut | set  (which game function moves the camera)
    float mouse_counts_per_degree = 8.0f;
    bool only_when_focused = true;
    bool show_hints = true;
    int toggle_key = 0x23;               // End
    int recenter_key = 0x24;             // Home
    int debug_log_seconds = 0;
    float look_input_threshold = 0.02f;  // stick / mouse look above this = player is turning
    float look_hold_s = 0.25f;           // keep off the camera this long after the player turns
    float min_step_deg = 0.25f;          // ignore camera changes smaller than this
    float max_speed_deg_s = 360.0f;      // fastest the mod will turn the camera
    float resume_time_s = 0.8f;
    std::string vehicle_method = "mouse"; // vehicles: mouse (small mouse moves) | camera (camera setter, tested first)
    bool vehicle_offset_mode = true;     // vehicles: write a look offset around the car's forward direction
    float vehicle_return_time_s = 1.2f;  // glide time back to forward + head look after using the stick
    float vehicle_input_mix = 0.8f;      // in vehicles: mostly head, a little eyes
    float vehicle_max_yaw = 100.0f;
    float vehicle_smoothing = 1.4f;      // smoothing times are multiplied by this in vehicles
    float max_camera_heading_rad = 2.6f; // don't steer a camera already pointing further back than this          // fade-in time after the player stops turning           // >0 = write a status line to the log every N seconds
    LookSettings look{};
    TrackerConfig tracker{};
};

// Parses text in INI form into cfg. Unknown keys are ignored.
void parse_config(const std::string& text, Config& cfg);

// Key names: F1..F24, Home, End, Insert, Delete, PageUp, PageDown, Pause,
// ScrollLock, NumPad0..NumPad9, A..Z, 0..9, or a hex code like 0x7B. 0 = off.
int parse_key(const std::string& name);

// The default file written on first run.
const char* default_config_text();

} // namespace tfp
