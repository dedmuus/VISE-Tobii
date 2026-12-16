// trackers.hpp -- head/eye data sources, read on a background thread.
//
//  * Tobii Stream Engine: tobii_stream_engine.dll is loaded at run time from
//    the user's PC (this project ships no Tobii files). Gives head pose + gaze.
//  * opentrack UDP: listens on 127.0.0.1:<port> for opentrack's "UDP over
//    network" output (6 doubles: x, y, z, yaw, pitch, roll). Works with any
//    tracker opentrack supports, including its own Tobii input and webcams.
#pragma once

#include "look_math.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tfp {

struct TrackerConfig {
    std::string source = "auto";          // auto | tobii | opentrack
    std::string tobii_dll;                // optional full path to tobii_stream_engine.dll
    int opentrack_port = 4242;
    bool opentrack_invert_yaw = false;    // opentrack sends yaw positive = right by default
    bool opentrack_invert_pitch = false;
    std::string plugin_dir;               // folder holding this .asi
};

struct TrackerSample {
    HeadPose head{};
    Gaze gaze{};
    double head_age_s = 1e9;              // seconds since the last valid head sample
    double gaze_age_s = 1e9;
    std::string source;                   // "tobii", "opentrack" or ""
};

using LogFn = std::function<void(const std::string&)>;

class TrackerHub {
public:
    TrackerHub() = default;
    ~TrackerHub();
    TrackerHub(const TrackerHub&) = delete;
    TrackerHub& operator=(const TrackerHub&) = delete;

    void start(const TrackerConfig& cfg, LogFn log);
    void stop();
    TrackerSample latest() const;
    std::string status() const;

    // Called from the tracker threads.
    void push_head(const HeadPose& h, const char* source);
    void push_gaze(const Gaze& g, const char* source);
    void set_status(const std::string& s);

private:
    void run_tobii();
    void run_opentrack();

    TrackerConfig cfg_{};
    LogFn log_;
    std::atomic<bool> stop_{false};
    std::vector<std::thread> threads_;

    mutable std::mutex mu_;
    HeadPose head_{};
    Gaze gaze_{};
    uint64_t head_ms_ = 0, gaze_ms_ = 0;
    std::string head_src_, status_;
};

uint64_t now_ms();

} // namespace tfp
