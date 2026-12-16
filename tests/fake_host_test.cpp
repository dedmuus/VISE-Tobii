// Offline test: runs the real plugin against a fake VISE host and a fake game
// camera, feeding head poses, and checks the camera is moved as expected.
// Build: see CMakeLists.txt (TFP_FAKE_HOST_TEST, Linux/macOS only).
#include <vise.h>
#include <vise_natives.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" vise_status_t vise_plugin_init(const vise_host_api_v1*, vise_plugin_info_v1*);
extern "C" void vise_plugin_shutdown(const vise_host_api_v1*);
extern "C" void tfp_test_push(float yaw, float pitch, bool gaze, float gx, float gy);
extern "C" float tfp_test_applied_yaw();
extern "C" void tfp_test_set_mouse(void (*fn)(long, long));
extern "C" void tfp_test_set_stick(float v);

namespace C = vise::natives::CAMERA;
namespace {
struct Game {
    float rel_h = 0.0f, rel_p = 0.0f;     // radians
    int32_t timer = 1000;
    bool first_person = true, aiming = false, paused = false;
    float look_input = 0.0f;   // right stick / mouse look
    bool in_vehicle = false;
    bool additive_vehicle = false;
    bool backseat_vehicle = false;   // any write sends the camera to the back seat   // a vehicle camera that adds what we write (runaway model)
    int cuts = 0;
    int vehicle_cuts = 0;
    float deg_per_count = 0.05f;
    float mouse_look_now = 0.0f, mouse_look_next = 0.0f;   // our own mouse moves show up as look input   // mouse: 20 counts per degree (the mod starts by guessing 8)
} game;
float pending_h = 0.0f, pending_p = 0.0f;   // the car camera eases mouse look in over a few frames
void fake_mouse(long mx, long my)
{
    // mouse right = turn right = heading goes down; mouse down = look down
    pending_h -= static_cast<float>(mx) * game.deg_per_count * 0.0174533f;
    pending_p -= static_cast<float>(my) * game.deg_per_count * 0.0174533f;
    game.mouse_look_next = std::fmin(1.0f, static_cast<float>(std::labs(mx) + std::labs(my)) / 40.0f);
}
vise_tick_fn tick_fn = nullptr;
void* tick_user = nullptr;
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

float f32(uint64_t v) { float f; uint32_t u = static_cast<uint32_t>(v); std::memcpy(&f, &u, 4); return f; }
uint64_t from_f32(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }

void VISE_CALL h_log(void*, vise_log_level_t, vise_str_view_t m) { std::printf("  [log] %.*s\n", static_cast<int>(m.len), m.data); }
vise_status_t VISE_CALL h_reg(void*, vise_tick_fn fn, void* u, vise_handle_t* out) { tick_fn = fn; tick_user = u; out->id = 1; return VISE_OK; }
vise_status_t VISE_CALL h_unreg(void*, vise_handle_t) { tick_fn = nullptr; return VISE_OK; }
vise_status_t VISE_CALL h_cap(void*, vise_str_view_t n, int32_t* p)
{
    const std::string s(n.data, n.len);
    *p = (s == "script_tick" || s == "natives") ? 1 : 0;
    return VISE_OK;
}
vise_status_t VISE_CALL h_native(void*, uint64_t h, vise_native_ctx_v1* c)
{
    c->return_count = 1;
    c->returns[0] = 0;
    if (h == vise::natives::MISC::GET_GAME_TIMER) { if (!game.paused) game.timer += 16; c->returns[0] = static_cast<uint64_t>(game.timer); }
    else if (h == vise::natives::PAD::GET_CONTROL_NORMAL || h == vise::natives::PAD::GET_CONTROL_UNBOUND_NORMAL) c->returns[0] = from_f32(std::fmax(game.look_input, game.mouse_look_now));
    else if (h == vise::natives::PED::IS_PED_IN_ANY_VEHICLE) c->returns[0] = game.in_vehicle;
    else if (h == vise::natives::MISC::GET_FRAME_TIME) c->returns[0] = from_f32(game.paused ? 0.0f : 0.016f);
    else if (h == vise::natives::PLAYER::PLAYER_PED_ID) { c->return_count = 2; c->returns[0] = 42; c->returns[1] = 0; }
    else if (h == C::_IS_IN_FULL_FIRST_PERSON_MODE) c->returns[0] = game.first_person;
    else if (h == C::IS_GAMEPLAY_CAM_RENDERING) c->returns[0] = 1;
    else if (h == C::IS_FIRST_PERSON_AIM_CAM_ACTIVE) c->returns[0] = game.aiming;
    else if (h == C::GET_GAMEPLAY_CAM_RELATIVE_HEADING) c->returns[0] = from_f32(game.rel_h);
    else if (h == C::GET_GAMEPLAY_CAM_RELATIVE_PITCH) c->returns[0] = from_f32(game.rel_p);
    else if (h == C::_CUT_GAMEPLAY_CAM_TO_RELATIVE_HEADING_AND_PITCH) {
        CHECK(c->arg_count == 2);
        float h2 = f32(c->args[0]);
        float p2 = f32(c->args[1]);
        if (game.in_vehicle) ++game.vehicle_cuts;
        if (game.in_vehicle && game.additive_vehicle) {
            // like the real car camera seems to: adds what we write, stops at about 172 deg
            h2 += game.rel_h; p2 += game.rel_p;
            h2 = std::max(-3.0f, std::min(3.0f, h2));
        }
        if (game.in_vehicle && game.backseat_vehicle) h2 = -3.0f;   // any write -> back seat
        game.rel_h = h2; game.rel_p = p2; ++game.cuts; c->return_count = 0;
    }
    return VISE_OK;
}

void run(double seconds)
{
    for (double t = 0; t < seconds; t += 1.0 / 60.0) {
        game.mouse_look_now = game.mouse_look_next;
        const float eh = pending_h * 0.35f, ep = pending_p * 0.35f;   // camera catches up with the mouse
        game.rel_h += eh; pending_h -= eh;
        game.rel_p += ep; pending_p -= ep;
        game.mouse_look_next = 0.0f;
        tick_fn(tick_user, 1.0 / 60.0);
    }
}
float deg(float rad) { return rad * 57.2957795f; }
} // namespace

int main()
{
    vise_host_api_v1 api{};
    api.size = sizeof api;
    api.abi_major = VISE_ABI_MAJOR;
    api.abi_minor = VISE_ABI_MINOR;
    api.log = h_log;
    api.register_tick = h_reg;
    api.unregister_tick = h_unreg;
    api.query_capability = h_cap;
    api.invoke_native = h_native;
    vise_plugin_info_v1 info{};
    info.size = sizeof info;
    CHECK(vise_plugin_init(&api, &info) == VISE_OK);
    CHECK(tick_fn != nullptr);

    // Calibrate at a slightly-off centre: 30+ samples looking straight.
    for (int i = 0; i < 40; ++i) { tfp_test_push(3.0f, 0.0f, false, 0, 0); run(1.0 / 60.0); }
    CHECK(std::fabs(deg(game.rel_h)) < 0.5f);

    // Turn head 25 deg left of centre (no eye data): camera should end ~120 deg left (+heading).
    for (int i = 0; i < 90; ++i) { tfp_test_push(28.0f, 0.0f, false, 0, 0); run(1.0 / 60.0); }
    std::printf("head left: rel heading %.1f deg\n", deg(game.rel_h));
    CHECK(deg(game.rel_h) > 115.0f && deg(game.rel_h) < 121.0f);

    // Player moves the mouse 10 deg right meanwhile -- our offset must ride on top, not erase it.
    game.rel_h -= 10.0f / 57.2957795f;
    for (int i = 0; i < 30; ++i) { tfp_test_push(28.0f, 0.0f, false, 0, 0); run(1.0 / 60.0); }
    CHECK(std::fabs(deg(game.rel_h) - 110.0f) < 1.5f);

    // Head back to centre: offset returns, mouse change stays.
    for (int i = 0; i < 90; ++i) { tfp_test_push(3.0f, 0.0f, false, 0, 0); run(1.0 / 60.0); }
    std::printf("head centre: rel heading %.1f deg\n", deg(game.rel_h));
    CHECK(std::fabs(deg(game.rel_h) + 10.0f) < 1.0f);

    // Eyes at the right edge (head centred) turn the view right by half the max angle.
    for (int i = 0; i < 120; ++i) { tfp_test_push(3.0f, 0.0f, true, 1.0f, 0.5f); run(1.0 / 60.0); }
    std::printf("gaze right: rel heading %.1f deg\n", deg(game.rel_h));
    CHECK(deg(game.rel_h) < -65.0f && deg(game.rel_h) > -71.0f);

    // Eyes back to the middle.
    for (int i = 0; i < 120; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    CHECK(std::fabs(deg(game.rel_h) + 10.0f) < 1.0f);

    // Leaving first person eases the offset away.
    for (int i = 0; i < 90; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    game.rel_h = 0.0f;
    const float before = tfp_test_applied_yaw();
    game.first_person = false;
    for (int i = 0; i < 120; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("left first person: applied %.2f -> %.2f, rel heading %.1f\n", before, tfp_test_applied_yaw(), deg(game.rel_h));
    CHECK(std::fabs(tfp_test_applied_yaw()) < 0.01f);
    CHECK(std::fabs(deg(game.rel_h) + before) < 1.0f);

    // Paused: never touches the camera.
    game.first_person = true;
    game.paused = true;
    const int cuts = game.cuts;
    for (int i = 0; i < 60; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    CHECK(game.cuts == cuts);
    game.paused = false;

    // Aiming eases back to centre too.
    for (int i = 0; i < 60; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    CHECK(tfp_test_applied_yaw() > 55.0f);  // head full turn, eyes centred = half of 120
    game.aiming = true;
    for (int i = 0; i < 120; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    CHECK(std::fabs(tfp_test_applied_yaw()) < 0.01f);

    // Player turning with the stick: the mod must keep off the camera completely.
    game.aiming = false;
    game.look_input = 0.6f;
    const int cuts2 = game.cuts;
    for (int i = 0; i < 60; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("turning with stick: %d camera moves\n", game.cuts - cuts2);
    CHECK(game.cuts == cuts2);
    // Stick released: catches up smoothly afterwards.
    game.look_input = 0.0f;
    for (int i = 0; i < 120; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    CHECK(tfp_test_applied_yaw() > 55.0f);
    // Turn with the stick while moving the head back to centre, then let go:
    // the view must fade in gently, never snap.
    game.look_input = 0.6f;
    for (int i = 0; i < 60; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    game.look_input = 0.0f;
    float biggest = 0.0f, last = game.rel_h;
    for (int i = 0; i < 120; ++i) {
        tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f);
        run(1.0 / 60.0);
        biggest = std::max(biggest, std::fabs(deg(game.rel_h - last)));
        last = game.rel_h;
    }
    std::printf("after letting go: biggest per-frame move %.2f deg\n", biggest);
    CHECK(biggest < 2.5f);

    // Holding the head still: no camera moves at all (no per-frame fighting).
    const int cuts3 = game.cuts;
    for (int i = 0; i < 60; ++i) { tfp_test_push(28.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("head still: %d camera moves\n", game.cuts - cuts3);
    CHECK(game.cuts - cuts3 <= 1);

    // ---- Cars ----------------------------------------------------------------
    // In-game logs: the car camera's setter does not do what it says, so in cars
    // the mod must only use mouse moves (never the setter), learn the mouse speed,
    // stack with the stick, and keep working after the stick is used.
    tfp_test_set_mouse(&fake_mouse);
    for (int i = 0; i < 120; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    game.in_vehicle = true;
    game.vehicle_cuts = 0;
    game.rel_h = -1.14f;   // getting in: camera turned (-65 deg in the log), then settles
    for (int i = 0; i < 40; ++i) { game.rel_h *= 0.88f; tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    for (int i = 0; i < 150; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    const float seated = deg(game.rel_h);
    // Look left with the head (+25 deg head turn) and back, a few times; the car drifts a bit.
    int behind = 0;
    float worst = 0.0f, prev = game.rel_h, peak = 0.0f;
    for (int i = 0; i < 900; ++i) {
        const float t = static_cast<float>(i) / 60.0f;
        const float head = 3.0f + 22.0f * std::max(0.0f, std::sin(t * 0.9f));
        const float drift = 0.002f * std::sin(t * 1.3f);
        game.rel_h += drift;
        tfp_test_push(head, 0.0f, true, 0.5f, 0.5f);
        run(1.0 / 60.0);
        if (std::fabs(deg(game.rel_h)) > 120.0f) ++behind;
        worst = std::max(worst, std::fabs(deg(game.rel_h - prev - drift)));
        peak = std::max(peak, deg(game.rel_h) - seated);
        prev = game.rel_h;
    }
    std::printf("car: %d camera-setter writes, %d frames looking back, biggest move %.2f deg/frame, looked %.1f deg left\n",
                game.vehicle_cuts, behind, worst, peak);
    CHECK(game.vehicle_cuts == 0);
    CHECK(behind == 0);
    CHECK(worst < 2.5f);
    CHECK(peak > 30.0f);
    // Looking into a corner: head turns slowly and steadily one way, then back.
    // The camera must follow without stop-go (no reversals, no stalls).
    {
        int reversals = 0, stalls = 0;
        float pv = 0.0f, pr = game.rel_h;
        for (int i = 0; i < 240; ++i) {
            const float t = static_cast<float>(i) / 240.0f;
            tfp_test_push(3.0f + 20.0f * t, 0.0f, true, 0.5f, 0.5f);
            run(1.0 / 60.0);
            const float vel = deg(game.rel_h - pr);
            pr = game.rel_h;
            if (i > 30) {
                if (vel * pv < -0.0001f && std::fabs(vel) + std::fabs(pv) > 0.1f) { ++reversals; std::printf("  flip at %d: %.3f -> %.3f\n", i, pv, vel); }
                if (std::fabs(vel) < 0.02f) ++stalls;
            }
            pv = vel;
        }
        std::printf("car corner look: %d direction flips, %d stalled frames\n", reversals, stalls);
        CHECK(reversals == 0);
        CHECK(stalls < 10);
    }
    // Head back to the middle: the camera comes back to where it was.
    for (int i = 0; i < 240; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("car: head back to middle, camera %.1f deg (seated %.1f)\n", deg(game.rel_h), seated);
    CHECK(std::fabs(deg(game.rel_h) - seated) < 6.0f);
    // Stick: look right, let go. No snap, and head look works again afterwards.
    game.look_input = 0.7f;
    for (int i = 0; i < 30; ++i) { game.rel_h -= 0.02f; tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    game.look_input = 0.0f;
    const float after_stick = game.rel_h;
    float jump = 0.0f; prev = game.rel_h;
    for (int i = 0; i < 120; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); jump = std::max(jump, std::fabs(deg(game.rel_h - prev))); prev = game.rel_h; }
    std::printf("car after stick: moved %.2f deg while head still (biggest %.2f deg/frame)\n", deg(game.rel_h - after_stick), jump);
    CHECK(std::fabs(deg(game.rel_h - after_stick)) < 1.0f);
    const float before_head = game.rel_h;
    for (int i = 0; i < 120; ++i) { tfp_test_push(25.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("car after stick: head look moves camera %.1f deg\n", deg(game.rel_h - before_head));
    CHECK(deg(game.rel_h - before_head) > 20.0f);
    CHECK(game.vehicle_cuts == 0);
    // Same with a controller the mod can read (DualSense): the right stick is the signal,
    // our own mouse moves never count as "you are turning".
    tfp_test_set_stick(0.0f);
    for (int i = 0; i < 120; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    const float pad_rest = game.rel_h;
    for (int i = 0; i < 120; ++i) { tfp_test_push(25.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("car (pad): head look moves camera %.1f deg\n", deg(game.rel_h - pad_rest));
    CHECK(deg(game.rel_h - pad_rest) > 20.0f);
    tfp_test_set_stick(0.8f);
    game.look_input = 0.8f;
    for (int i = 0; i < 30; ++i) { game.rel_h -= 0.02f; tfp_test_push(25.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    tfp_test_set_stick(0.0f);
    game.look_input = 0.0f;
    const float pad_after = game.rel_h;
    for (int i = 0; i < 90; ++i) { tfp_test_push(25.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }
    std::printf("car (pad): after stick, camera drifted %.2f deg with head still\n", deg(game.rel_h - pad_after));
    CHECK(std::fabs(deg(game.rel_h - pad_after)) < 1.5f);
    game.in_vehicle = false;
    for (int i = 0; i < 60; ++i) { tfp_test_push(3.0f, 0.0f, true, 0.5f, 0.5f); run(1.0 / 60.0); }

    vise_plugin_shutdown(&api);
    if (failures) { std::printf("%d check(s) failed\n", failures); return 1; }
    std::printf("fake host test passed\n");
    return 0;
}
