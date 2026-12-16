// trackers.cpp -- see trackers.hpp.
#include "trackers.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

namespace tfp {

uint64_t now_ms()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

TrackerHub::~TrackerHub() { stop(); }

void TrackerHub::start(const TrackerConfig& cfg, LogFn log)
{
    stop();
    cfg_ = cfg;
    log_ = std::move(log);
    stop_ = false;
    const bool want_tobii = cfg_.source == "auto" || cfg_.source == "tobii";
    const bool want_ot = cfg_.source == "auto" || cfg_.source == "opentrack";
    if (want_tobii) threads_.emplace_back([this] { run_tobii(); });
    if (want_ot) threads_.emplace_back([this] { run_opentrack(); });
    if (threads_.empty()) {
        set_status("no tracker source selected (source=" + cfg_.source + ")");
    }
}

void TrackerHub::stop()
{
    stop_ = true;
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
    threads_.clear();
}

TrackerSample TrackerHub::latest() const
{
    std::lock_guard<std::mutex> lk(mu_);
    TrackerSample s{};
    const uint64_t now = now_ms();
    s.head = head_;
    s.gaze = gaze_;
    s.head_age_s = head_ms_ ? (now - head_ms_) / 1000.0 : 1e9;
    s.gaze_age_s = gaze_ms_ ? (now - gaze_ms_) / 1000.0 : 1e9;
    s.source = head_src_;
    return s;
}

std::string TrackerHub::status() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return status_;
}

void TrackerHub::set_status(const std::string& s)
{
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        changed = s != status_;
        status_ = s;
    }
    if (changed && log_) log_(s);
}

void TrackerHub::push_head(const HeadPose& h, const char* source)
{
    std::lock_guard<std::mutex> lk(mu_);
    const uint64_t now = now_ms();
    // Prefer the direct Tobii connection over opentrack while it is fresh.
    if (std::strcmp(source, "opentrack") == 0 && head_src_ == "tobii" && now - head_ms_ < 500) return;
    if (!h.valid) return;
    head_ = h;
    head_ms_ = now;
    head_src_ = source;
}

void TrackerHub::push_gaze(const Gaze& g, const char* /*source*/)
{
    if (!g.valid) return;
    std::lock_guard<std::mutex> lk(mu_);
    gaze_ = g;
    gaze_ms_ = now_ms();
}

#ifdef _WIN32

// ---------------------------------------------------------------------------
// Tobii Stream Engine, loaded dynamically. Only the plain C functions and
// structs we need are declared here (as documented in Tobii's public API
// reference), so no Tobii files are part of this project.
// ---------------------------------------------------------------------------
namespace se {
constexpr int kOk = 0;
constexpr int kConnectionFailed = 5;
constexpr int kValid = 1;
constexpr int kFieldOfUseInteractive = 1;

struct Version { int major, minor, revision, build; };
struct HeadPoseRaw {
    int64_t timestamp_us;
    int position_validity;
    float position_xyz[3];
    int rotation_validity_xyz[3];
    float rotation_xyz[3];   // radians: x = pitch (up +), y = yaw (left +), z = roll
};
struct GazePointRaw {
    int64_t timestamp_us;
    int validity;
    float position_xy[2];    // 0..1, top-left origin
};

using UrlReceiver = void (*)(const char*, void*);
using HeadCb = void (*)(const HeadPoseRaw*, void*);
using GazeCb = void (*)(const GazePointRaw*, void*);

struct Api {
    HMODULE dll = nullptr;
    int (*get_api_version)(Version*) = nullptr;
    int (*api_create)(void**, const void*, const void*) = nullptr;
    int (*api_destroy)(void*) = nullptr;
    int (*enumerate)(void*, UrlReceiver, void*) = nullptr;
    void* device_create = nullptr;   // signature depends on major version
    int (*device_destroy)(void*) = nullptr;
    int (*process)(void*) = nullptr;
    int (*reconnect)(void*) = nullptr;
    int (*head_sub)(void*, HeadCb, void*) = nullptr;
    int (*head_unsub)(void*) = nullptr;
    int (*gaze_sub)(void*, GazeCb, void*) = nullptr;
    int (*gaze_unsub)(void*) = nullptr;
    const char* (*error_message)(int) = nullptr;
    Version ver{};

    template <typename T> bool get(T& fn, const char* name) {
        fn = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
        return fn != nullptr;
    }
    bool load(const std::wstring& path) {
        dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!dll) return false;
        bool ok = get(get_api_version, "tobii_get_api_version") && get(api_create, "tobii_api_create") &&
                  get(api_destroy, "tobii_api_destroy") && get(enumerate, "tobii_enumerate_local_device_urls") &&
                  get(device_destroy, "tobii_device_destroy") && get(process, "tobii_device_process_callbacks") &&
                  get(head_sub, "tobii_head_pose_subscribe") && get(head_unsub, "tobii_head_pose_unsubscribe");
        device_create = reinterpret_cast<void*>(GetProcAddress(dll, "tobii_device_create"));
        get(reconnect, "tobii_device_reconnect");
        get(gaze_sub, "tobii_gaze_point_subscribe");
        get(gaze_unsub, "tobii_gaze_point_unsubscribe");
        get(error_message, "tobii_error_message");
        ok = ok && device_create != nullptr && get_api_version(&ver) == kOk;
        if (!ok) { FreeLibrary(dll); dll = nullptr; }
        return ok;
    }
    int create_device(void* api, const char* url, void** dev) const {
        if (ver.major >= 4) {
            auto fn = reinterpret_cast<int (*)(void*, const char*, int, void**)>(device_create);
            return fn(api, url, kFieldOfUseInteractive, dev);
        }
        auto fn = reinterpret_cast<int (*)(void*, const char*, void**)>(device_create);
        return fn(api, url, dev);
    }
    std::string err(int e) const {
        if (error_message) { const char* m = error_message(e); if (m) return m; }
        return "error " + std::to_string(e);
    }
};
} // namespace se

static std::string narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

static std::wstring env(const wchar_t* name)
{
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring();
}

static bool file_exists(const std::wstring& p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void find_dll(const std::wstring& dir, int depth, std::vector<std::wstring>& out)
{
    if (dir.empty() || depth < 0 || out.size() > 16) return;
    const std::wstring direct = dir + L"\\tobii_stream_engine.dll";
    if (file_exists(direct)) out.push_back(direct);
    if (depth == 0) return;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (name == L"x86" || name == L"Win32") continue;   // 32-bit copies cannot load into the game
        find_dll(dir + L"\\" + name, depth - 1, out);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static std::vector<std::wstring> dll_candidates(const TrackerConfig& cfg)
{
    std::vector<std::wstring> c;
    if (!cfg.tobii_dll.empty()) c.push_back(widen(cfg.tobii_dll));
    const std::wstring plug = widen(cfg.plugin_dir);
    if (!plug.empty()) {
        c.push_back(plug + L"\\tobii_stream_engine.dll");
        c.push_back(plug + L"\\tobii-first-person\\tobii_stream_engine.dll");
    }
    std::vector<std::wstring> found;
    const std::wstring pf = env(L"ProgramFiles"), pf86 = env(L"ProgramFiles(x86)"), pd = env(L"ProgramData");
    const std::wstring local = env(L"LOCALAPPDATA");
    for (const auto& root : {pf, pf86, pd}) {
        if (root.empty()) continue;
        find_dll(root + L"\\Tobii", 4, found);
        find_dll(root + L"\\opentrack", 2, found);
    }
    if (!local.empty()) {
        find_dll(local + L"\\Tobii", 3, found);
        find_dll(local + L"\\Programs\\opentrack", 2, found);
    }
    for (auto& f : found) c.push_back(f);
    // Finally let Windows search its normal DLL path.
    c.push_back(L"tobii_stream_engine.dll");
    return c;
}

void TrackerHub::run_tobii()
{
    se::Api api{};
    std::wstring loaded;
    for (const auto& p : dll_candidates(cfg_)) {
        if (p.find(L'\\') != std::wstring::npos && !file_exists(p)) continue;
        if (api.load(p)) { loaded = p; break; }
    }
    if (!api.dll) {
        set_status("tobii: tobii_stream_engine.dll not found (install Tobii Experience, or put the DLL next to the .asi)");
        return;
    }
    {
        char v[64];
        std::snprintf(v, sizeof v, "%d.%d.%d.%d", api.ver.major, api.ver.minor, api.ver.revision, api.ver.build);
        if (log_) log_("tobii: loaded Stream Engine " + std::string(v) + " from " + narrow(loaded));
    }

    void* tapi = nullptr;
    if (int e = api.api_create(&tapi, nullptr, nullptr); e != se::kOk || !tapi) {
        set_status("tobii: could not start Stream Engine (" + api.err(e) + ")");
        FreeLibrary(api.dll);
        return;
    }

    struct Ctx { TrackerHub* hub; };
    Ctx ctx{this};
    auto head_cb = [](const se::HeadPoseRaw* p, void* u) {
        if (!p) return;
        HeadPose h{};
        const bool yaw_ok = p->rotation_validity_xyz[1] == se::kValid;
        const bool pitch_ok = p->rotation_validity_xyz[0] == se::kValid;
        h.valid = yaw_ok || pitch_ok;
        constexpr float kDeg = 57.29577951f;
        h.yaw = yaw_ok ? p->rotation_xyz[1] * kDeg : 0.0f;
        h.pitch = pitch_ok ? p->rotation_xyz[0] * kDeg : 0.0f;
        static_cast<Ctx*>(u)->hub->push_head(h, "tobii");
    };
    auto gaze_cb = [](const se::GazePointRaw* g, void* u) {
        if (!g || g->validity != se::kValid) return;
        Gaze z{};
        z.valid = true;
        z.x = g->position_xy[0];
        z.y = g->position_xy[1];
        static_cast<Ctx*>(u)->hub->push_gaze(z, "tobii");
    };

    void* dev = nullptr;
    bool head_on = false, gaze_on = false;
    uint64_t next_try = 0;
    while (!stop_) {
        if (!dev) {
            if (now_ms() < next_try) { Sleep(100); continue; }
            next_try = now_ms() + 5000;
            std::string url;
            api.enumerate(tapi, [](const char* u, void* out) {
                auto* s = static_cast<std::string*>(out);
                if (s->empty() && u) *s = u;
            }, &url);
            if (url.empty()) { set_status("tobii: no eye tracker found (is it plugged in and is Tobii Experience running?)"); continue; }
            if (int e = api.create_device(tapi, url.c_str(), &dev); e != se::kOk || !dev) {
                dev = nullptr;
                set_status("tobii: could not connect to " + url + " (" + api.err(e) + ")");
                continue;
            }
            int e = api.head_sub(dev, head_cb, &ctx);
            head_on = e == se::kOk;
            if (!head_on) set_status("tobii: head tracking not available (" + api.err(e) + "); eye tracking only");
            if (api.gaze_sub) {
                e = api.gaze_sub(dev, gaze_cb, &ctx);
                gaze_on = e == se::kOk;
            }
            if (head_on || gaze_on) {
                set_status(std::string("tobii: connected to ") + url + " (head " + (head_on ? "on" : "off") +
                           ", eyes " + (gaze_on ? "on" : "off") + ")");
            }
        }
        const int e = api.process(dev);
        if (e == se::kConnectionFailed && api.reconnect) {
            set_status("tobii: connection lost, reconnecting");
            if (api.reconnect(dev) != se::kOk) Sleep(500);
        }
        Sleep(4);
    }
    if (dev) {
        if (head_on) api.head_unsub(dev);
        if (gaze_on && api.gaze_unsub) api.gaze_unsub(dev);
        api.device_destroy(dev);
    }
    api.api_destroy(tapi);
    FreeLibrary(api.dll);
}

void TrackerHub::run_opentrack()
{
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { set_status("opentrack: winsock failed"); return; }
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { WSACleanup(); return; }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(cfg_.opentrack_port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        if (log_) log_("opentrack: port " + std::to_string(cfg_.opentrack_port) + " busy, opentrack input off");
        closesocket(s);
        WSACleanup();
        return;
    }
    DWORD timeout = 200;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    bool announced = false;
    while (!stop_) {
        double d[6]{};
        const int n = recv(s, reinterpret_cast<char*>(d), sizeof d, 0);
        if (n != static_cast<int>(sizeof d)) continue;
        HeadPose h{};
        h.valid = std::isfinite(d[3]) && std::isfinite(d[4]);
        // opentrack: yaw positive = right, pitch positive = up. Ours: yaw positive = left.
        h.yaw = static_cast<float>(-d[3]) * (cfg_.opentrack_invert_yaw ? -1.0f : 1.0f);
        h.pitch = static_cast<float>(d[4]) * (cfg_.opentrack_invert_pitch ? -1.0f : 1.0f);
        push_head(h, "opentrack");
        if (!announced) { announced = true; if (log_) log_("opentrack: receiving head data on port " + std::to_string(cfg_.opentrack_port)); }
    }
    closesocket(s);
    WSACleanup();
}

#else  // !_WIN32: trackers are Windows-only; keep the hub inert for tests.

void TrackerHub::run_tobii() { set_status("tobii: Windows only"); }
void TrackerHub::run_opentrack() {}

#endif

} // namespace tfp
