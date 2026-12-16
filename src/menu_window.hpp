// menu_window.hpp -- draws the settings page in its own small window that sits
// over the game (owned by the game window, never takes focus), the same way the
// radio mod's pause panel does. The game keeps focus, so input still goes through
// the game and our tick; this window only paints what the tick hands it.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace tfp {

struct MenuView {
    bool visible = false;
    std::string title;
    std::vector<std::pair<std::string, std::string>> rows;   // label, value
    int selected = 0;
    std::string help;
    bool help_is_note = false;
    std::vector<std::string> footer;
};

// Starts the window thread (no-op off Windows). game_window is an HWND.
void menu_window_start(void* game_window);
void menu_window_show(const MenuView& v);
void menu_window_stop();

} // namespace tfp
