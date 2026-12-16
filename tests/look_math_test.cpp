// Platform-free tests for the look-around math and the settings parser.
#include "config.hpp"
#include "look_math.hpp"

#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

int main()
{
    using namespace tfp;
    LookSettings s{};

    // Deadzone and full range
    CHECK(shape(1.0f, 1.5f, 25.0f, 1.4f) == 0.0f);
    CHECK(near(shape(25.0f, 1.5f, 25.0f, 1.4f), 1.0f));
    CHECK(near(shape(-40.0f, 1.5f, 25.0f, 1.4f), -1.0f));
    CHECK(shape(10.0f, 1.5f, 25.0f, 1.4f) < (10.0f - 1.5f) / 23.5f);  // curve calms the middle
    CHECK(shape(NAN, 1.5f, 25.0f, 1.0f) == 0.0f);

    // Head: turning left 25 deg gives +max_yaw (left), up gives +pitch
    HeadPose centre{true, 2.0f, -1.0f};
    HeadPose h{true, 27.0f, -1.0f};
    Offset o = head_offset(h, centre, s);
    CHECK(near(o.yaw, s.max_yaw_deg));
    CHECK(near(o.pitch, 0.0f));
    h = {true, 2.0f, 14.0f};
    o = head_offset(h, centre, s);
    CHECK(near(o.pitch, s.max_pitch_deg));
    s.invert_yaw = true;
    h = {true, 27.0f, -1.0f};
    CHECK(near(head_offset(h, centre, s).yaw, -s.max_yaw_deg));
    s.invert_yaw = false;
    CHECK(head_offset(HeadPose{}, centre, s).yaw == 0.0f);

    // Gaze: middle does nothing, right edge turns right (negative yaw), top edge looks up
    CHECK(near(gaze_offset(Gaze{true, 0.5f, 0.5f}, s).yaw, 0.0f));
    CHECK(near(gaze_offset(Gaze{true, 0.7f, 0.5f}, s).yaw, 0.0f));
    CHECK(near(gaze_offset(Gaze{true, 1.0f, 0.5f}, s).yaw, -s.gaze_max_yaw_deg));
    CHECK(near(gaze_offset(Gaze{true, 0.0f, 0.5f}, s).yaw, s.gaze_max_yaw_deg));
    CHECK(near(gaze_offset(Gaze{true, 0.5f, 0.0f}, s).pitch, s.gaze_max_pitch_deg));
    s.gaze_enabled = false;
    CHECK(gaze_offset(Gaze{true, 1.0f, 0.5f}, s).yaw == 0.0f);

    // Smoothing is frame-rate independent
    float a = 0.0f, b = 0.0f;
    for (int i = 0; i < 60; ++i) a = approach(a, 10.0f, 1.0f / 60.0f, 0.1f);
    for (int i = 0; i < 144; ++i) b = approach(b, 10.0f, 1.0f / 144.0f, 0.1f);
    CHECK(near(a, b, 0.05f));
    CHECK(approach(3.0f, 7.0f, 0.016f, 0.0f) == 7.0f);
    CHECK(near(wrap180(190.0f), -170.0f));

    // Calibration
    CentreCalibrator c;
    c.add(HeadPose{true, 1.0f, 2.0f});
    c.add(HeadPose{true, 3.0f, 4.0f});
    c.add(HeadPose{});
    CHECK(c.ready(2) && near(c.centre().yaw, 2.0f) && near(c.centre().pitch, 3.0f));

    // Settings parser
    Config cfg{};
    parse_config(default_config_text(), cfg);
    CHECK(cfg.enabled && cfg.activate == "first_person" && cfg.toggle_key == 0x23 && cfg.recenter_key == 0x24);
    CHECK(near(cfg.look.max_yaw_deg, 90.0f) && cfg.tracker.opentrack_port == 4242 && cfg.tracker.source == "auto");
    parse_config("toggle_key = F8 ; comment\nmax_yaw=500\neye_tracking=off\nsource=opentrack\nactivate=bogus\n", cfg);
    CHECK(cfg.toggle_key == 0x77);
    CHECK(near(cfg.look.max_yaw_deg, 170.0f));
    CHECK(!cfg.look.gaze_enabled);
    CHECK(cfg.tracker.source == "opentrack");
    CHECK(cfg.activate == "first_person");
    CHECK(parse_key("NumPad5") == 0x65 && parse_key("0x7b") == 0x7B && parse_key("q") == 'Q' && parse_key("none") == 0);
    CHECK(parse_key("banana") == -1);

    if (failures) { std::printf("%d test(s) failed\n", failures); return 1; }
    std::printf("all tests passed\n");
    return 0;
}
