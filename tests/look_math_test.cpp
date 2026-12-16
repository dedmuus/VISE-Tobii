// Platform-free tests for the look-around math and the settings parser.
#include "config.hpp"
#include "look_math.hpp"
#include "settings_menu.hpp"

#include <string>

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

    // Star Citizen style blend
    {
        LookSettings sc{};
        HeadPose c0{true, 0.0f, 0.0f};
        Gaze mid{true, 0.5f, 0.5f}, right{true, 1.0f, 0.5f}, left{true, 0.0f, 0.5f};
        // Head only at full turn, eyes centred: half the max angle (mix 0.5)
        CHECK(near(sc_offset(HeadPose{true, 25.0f, 0.0f}, c0, mid, sc).yaw, 60.0f));
        // Eyes at right edge, head centred: half the max angle to the right
        CHECK(near(sc_offset(HeadPose{true, 0.0f, 0.0f}, c0, right, sc).yaw, -60.0f));
        // No eye data: head gets the full range
        CHECK(near(sc_offset(HeadPose{true, 25.0f, 0.0f}, c0, Gaze{}, sc).yaw, 120.0f));
        // No head data: eyes get the full range
        CHECK(near(sc_offset(HeadPose{}, c0, left, sc).yaw, 120.0f));
        // Camera boost: head half-turned left + eyes at the left edge > without boost
        LookSettings nb = sc; nb.camera_boost = 0.0f;
        const float boosted = sc_offset(HeadPose{true, 12.0f, 0.0f}, c0, left, sc).yaw;
        const float plain = sc_offset(HeadPose{true, 12.0f, 0.0f}, c0, left, nb).yaw;
        CHECK(boosted > plain + 5.0f);
        // Boost does not apply when eyes go the other way
        CHECK(near(sc_offset(HeadPose{true, 12.0f, 0.0f}, c0, right, sc).yaw,
                   sc_offset(HeadPose{true, 12.0f, 0.0f}, c0, right, nb).yaw));
        // Centre stabilisation: small head wobble does nothing
        CHECK(sc_offset(HeadPose{true, 2.0f, 1.0f}, c0, mid, sc).yaw == 0.0f);
        // Auto centre creeps toward the head when near the middle, not when far
        HeadPose cc{true, 0.0f, 0.0f};
        for (int i = 0; i < 600; ++i) auto_center(cc, HeadPose{true, 3.0f, 0.0f}, 0.1f, sc);
        CHECK(cc.yaw > 2.0f);
        HeadPose cf{true, 0.0f, 0.0f};
        for (int i = 0; i < 600; ++i) auto_center(cf, HeadPose{true, 20.0f, 0.0f}, 0.1f, sc);
        CHECK(cf.yaw == 0.0f);
    }

    // Spring: reaches the target, never overshoots, starts gently
    {
        Spring sp;
        float maxx = 0.0f, first = 0.0f;
        for (int i = 0; i < 120; ++i) { sp.update(10.0f, 1.0f / 60.0f, 0.5f); maxx = std::max(maxx, sp.x); if (i == 0) first = sp.x; }
        CHECK(near(sp.x, 10.0f, 0.05f));
        CHECK(maxx <= 10.001f);
        CHECK(first < 0.2f);   // no jump on the first frame
    }
    // Fixation filter: a quick glance is ignored, a steady look is followed
    {
        FixationFilter f;
        f.update(Gaze{true, 0.5f, 0.5f}, 0.016f, 0.06f, 0.12f);
        for (int i = 0; i < 4; ++i) f.update(Gaze{true, 0.95f, 0.5f}, 0.016f, 0.06f, 0.12f);   // 64 ms glance
        for (int i = 0; i < 2; ++i) f.update(Gaze{true, 0.5f, 0.5f}, 0.016f, 0.06f, 0.12f);
        CHECK(near(f.settled(true).x, 0.5f, 0.02f));
        for (int i = 0; i < 20; ++i) f.update(Gaze{true, 0.95f, 0.5f}, 0.016f, 0.06f, 0.12f);  // 320 ms look
        CHECK(f.settled(true).x > 0.9f);
    }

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
    CHECK(cfg.look.sc_style && near(cfg.look.max_yaw_deg, 120.0f) && cfg.tracker.opentrack_port == 4242 && cfg.tracker.source == "auto");
    parse_config("toggle_key = F8 ; comment\nmax_yaw=500\neye_tracking=off\nsource=opentrack\nactivate=bogus\n", cfg);
    CHECK(cfg.toggle_key == 0x77);
    CHECK(near(cfg.look.max_yaw_deg, 170.0f));
    CHECK(!cfg.look.gaze_enabled);
    CHECK(cfg.tracker.source == "opentrack");
    CHECK(cfg.activate == "first_person");
    CHECK(parse_key("NumPad5") == 0x65 && parse_key("0x7b") == 0x7B && parse_key("q") == 'Q' && parse_key("none") == 0);
    CHECK(parse_key("banana") == -1);

    // In-game settings page: every change goes into the .ini text and back out.
    {
        std::string ini = default_config_text();
        Config c{};
        parse_config(ini, c);
        const auto& rows = menu_rows();
        for (const auto& r : rows) {
            if (r.kind == RowKind::Action) continue;
            const std::string before = row_value(r, c);
            CHECK(!before.empty());
            std::string t = ini;
            Config c2 = c;
            if (row_step(r, c, +1, t) || row_step(r, c, -1, t)) {
                c2 = Config{};
                parse_config(t, c2);
                if (row_value(r, c2) == before) std::printf("row %s did not change\n", r.label);
                CHECK(row_value(r, c2) != before);
            }
        }
        // numbers stop at their limits
        const MenuRow* mix = nullptr;
        for (const auto& r : rows) if (std::string(r.key) == "input_mix") mix = &r;
        CHECK(mix != nullptr);
        std::string t = "input_mix=1\n";
        Config c3{};
        parse_config(t, c3);
        CHECK(!row_step(*mix, c3, +1, t));
        CHECK(row_step(*mix, c3, -1, t) && get_ini_value(t, "input_mix") == "0.95");
        // set_ini_value keeps comments and other lines, replaces only the key
        std::string x = "; hi\r\nmax_yaw=120 ; note\r\nmax_pitch=50\r\n";
        set_ini_value(x, "max_yaw", "90");
        CHECK(x == "; hi\r\nmax_yaw=90\r\nmax_pitch=50\r\n");
        set_ini_value(x, "show_hints", "0");
        CHECK(x == "; hi\r\nmax_yaw=90\r\nmax_pitch=50\r\nshow_hints=0\r\n");
        CHECK(get_ini_value("; max_yaw=5\nmax_yaw = 7 ;c\n", "max_yaw") == "7");
        MenuCursor cur;
        cur.move(-1, 5);
        CHECK(cur.index == 4);
        cur.move(1, 5);
        CHECK(cur.index == 0);
    }

    if (failures) { std::printf("%d test(s) failed\n", failures); return 1; }
    std::printf("all tests passed\n");
    return 0;
}
