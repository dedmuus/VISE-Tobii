// menu_window.cpp -- see menu_window.hpp.
#include "menu_window.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cstring>
#include <thread>

namespace tfp {
namespace {

std::mutex g_mu;
MenuView g_view;
unsigned g_rev = 0;
std::atomic<bool> g_stop{false};
std::thread g_thread;
HWND g_game = nullptr;

std::wstring wide(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    w.resize(n > 0 ? static_cast<size_t>(n - 1) : 0);
    return w;
}

// Layout in "design pixels" for a 1080p screen; scaled to the game window.
constexpr int kW = 760, kRowH = 40, kTop = 84, kPad = 30;

int panel_height(const MenuView& v) { return kTop + kRowH * static_cast<int>(v.rows.size()) + 70 + 34 * static_cast<int>(v.footer.size()) + 26; }

void paint(HWND h, HDC dc, const MenuView& v)
{
    RECT rc{};
    GetClientRect(h, &rc);
    const int W = rc.right, H = rc.bottom;
    const float s = static_cast<float>(W) / kW;
    const auto S = [&](int x) { return static_cast<int>(static_cast<float>(x) * s + 0.5f); };

    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
    HGDIOBJ old_bmp = SelectObject(mem, bmp);
    SetBkMode(mem, TRANSPARENT);

    const auto fill = [&](int x, int y, int w, int hh, COLORREF c) {
        HBRUSH b = CreateSolidBrush(c);
        RECT r{x, y, x + w, y + hh};
        FillRect(mem, &r, b);
        DeleteObject(b);
    };
    const auto font = [&](int px, int weight) {
        return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };
    const auto text = [&](const std::string& t, int x, int y, int w, int hh, COLORREF c, UINT fmt) {
        SetTextColor(mem, c);
        RECT r{x, y, x + w, y + hh};
        const std::wstring ws = wide(t);
        DrawTextW(mem, ws.c_str(), static_cast<int>(ws.size()), &r, fmt | DT_NOPREFIX);
    };

    fill(0, 0, W, H, RGB(14, 16, 20));
    fill(0, 0, W, S(6), RGB(77, 217, 191));
    HFONT title = font(30, FW_BOLD), row = font(24, FW_SEMIBOLD), small = font(20, FW_NORMAL);
    HGDIOBJ old_font = SelectObject(mem, title);
    text(v.title, S(kPad), S(24), W - S(2 * kPad), S(40), RGB(255, 255, 255), DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    SelectObject(mem, row);
    int y = S(kTop);
    for (size_t i = 0; i < v.rows.size(); ++i) {
        const bool sel = static_cast<int>(i) == v.selected;
        if (sel) {
            fill(S(14), y, W - S(28), S(kRowH), RGB(32, 74, 68));
            fill(S(14), y, S(5), S(kRowH), RGB(77, 217, 191));
        }
        const COLORREF c = sel ? RGB(255, 255, 255) : RGB(205, 210, 215);
        text(v.rows[i].first, S(kPad + 6), y, W / 2, S(kRowH), c, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        if (!v.rows[i].second.empty()) {
            const std::string val = sel ? "<   " + v.rows[i].second + "   >" : v.rows[i].second;
            text(val, W / 2, y, W / 2 - S(kPad), S(kRowH), sel ? RGB(120, 255, 220) : RGB(170, 220, 205),
                 DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        }
        y += S(kRowH);
    }
    y += S(12);
    fill(S(20), y, W - S(40), std::max(1, S(2)), RGB(60, 64, 70));
    y += S(12);
    SelectObject(mem, small);
    text(v.help, S(kPad), y, W - S(2 * kPad), S(52), v.help_is_note ? RGB(120, 255, 220) : RGB(220, 222, 225), DT_LEFT | DT_WORDBREAK);
    y += S(58);
    for (const auto& f : v.footer) {
        text(f, S(kPad), y, W - S(2 * kPad), S(30), RGB(150, 156, 165), DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        y += S(34);
    }

    BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_font);
    DeleteObject(title);
    DeleteObject(row);
    DeleteObject(small);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

MenuView g_painted;

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;     // never steal focus from the game
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint(h, dc, g_painted);
        EndPaint(h, &ps);
        return 0;
    }
    default: break;
    }
    return DefWindowProcW(h, m, w, l);
}

void run()
{
    HINSTANCE inst = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&proc), &inst);
    WNDCLASSW wc{};
    wc.hInstance = inst;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"TobiiLookSettingsPanel";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    RegisterClassW(&wc);
    HWND panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, wc.lpszClassName, L"Tobii Look Settings",
                                 WS_POPUP, 0, 0, 100, 100, g_game, nullptr, inst, nullptr);
    if (!panel) { UnregisterClassW(wc.lpszClassName, inst); return; }
    SetLayeredWindowAttributes(panel, 0, 242, LWA_ALPHA);
    unsigned shown_rev = ~0u;
    RECT last{};
    while (!g_stop && IsWindow(g_game)) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        MenuView v;
        unsigned rev;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            v = g_view;
            rev = g_rev;
        }
        if (!v.visible || IsIconic(g_game)) {
            if (IsWindowVisible(panel)) ShowWindow(panel, SW_HIDE);
            Sleep(30);
            continue;
        }
        // Right-hand side of the game picture, like the game's own Settings page.
        RECT rc{};
        GetClientRect(g_game, &rc);
        POINT p{};
        ClientToScreen(g_game, &p);
        const float s = std::max(0.6f, static_cast<float>(rc.bottom) / 1080.0f);
        const int w = static_cast<int>(kW * s), hgt = static_cast<int>(static_cast<float>(panel_height(v)) * s);
        const int x = p.x + std::max<long>(0, rc.right - w - static_cast<int>(70 * s));
        const int y = p.y + std::max<long>(0, (rc.bottom - hgt) / 2);
        const RECT want{x, y, x + w, y + hgt};
        if (!IsWindowVisible(panel) || std::memcmp(&want, &last, sizeof want) != 0) {
            SetWindowPos(panel, HWND_TOP, x, y, w, hgt, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            last = want;
            shown_rev = ~0u;
        }
        if (rev != shown_rev) {
            g_painted = v;
            shown_rev = rev;
            InvalidateRect(panel, nullptr, FALSE);
            UpdateWindow(panel);
        }
        Sleep(15);
    }
    DestroyWindow(panel);
    UnregisterClassW(wc.lpszClassName, inst);
}

} // namespace

void menu_window_start(void* game_window)
{
    if (g_thread.joinable() || !game_window) return;
    g_game = static_cast<HWND>(game_window);
    g_stop = false;
    g_thread = std::thread(run);
}

void menu_window_show(const MenuView& v)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_view = v;
    ++g_rev;
}

void menu_window_stop()
{
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
}

} // namespace tfp

#else

namespace tfp {
void menu_window_start(void*) {}
void menu_window_show(const MenuView&) {}
void menu_window_stop() {}
} // namespace tfp

#endif
