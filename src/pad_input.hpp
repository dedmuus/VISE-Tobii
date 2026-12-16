// pad_input.hpp -- reads menu buttons from controllers while our settings page
// is open: Xbox-style pads (XInput, also Steam Input) and a DualSense / DualShock 4
// read directly over USB or Bluetooth. Only runs while the page is open.
#pragma once

#include <atomic>
#include <thread>

namespace tfp {

struct MenuButtons {
    bool up = false, down = false, left = false, right = false;
    bool accept = false, back = false;
};

class PadReader {
public:
    PadReader() = default;
    PadReader(const PadReader&) = delete;
    PadReader& operator=(const PadReader&) = delete;
    ~PadReader() { stop(); }

    void start();
    void stop();
    MenuButtons poll();          // all pads merged
    const char* sources() const; // for the log: which pads were seen

private:
    std::atomic<bool> run_{false};
    std::atomic<unsigned> ds_bits_{0};   // DualSense / DS4 buttons, MenuButtons packed
    std::atomic<bool> ds_seen_{false};
    std::atomic<bool> xi_seen_{false};
    std::thread thread_;
    void hid_loop();
};

} // namespace tfp
