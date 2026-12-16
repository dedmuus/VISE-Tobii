// settings_menu.hpp -- the in-game settings page (platform-free model).
// Each row edits one key of tobii-first-person.ini. A change rewrites that key
// in the ini text and the whole text is parsed again, so what you see in game,
// what the mod uses and what is saved are always the same.
#pragma once

#include "config.hpp"

#include <string>
#include <vector>

namespace tfp {

enum class RowKind { Toggle, Number, Choice, Action };

struct MenuRow {
    const char* label;
    const char* key;          // ini key ("" for actions)
    RowKind kind;
    float lo, hi, step;       // Number rows
    const char* help;
    std::vector<std::string> choices;   // Choice rows: ini values
    std::vector<std::string> names;     // Choice rows: what the player sees
};

const std::vector<MenuRow>& menu_rows();

// The value shown for row i with config c, e.g. "On", "0.50", "120°".
std::string row_value(const MenuRow& r, const Config& c);

// Applies one step (dir = -1 / +1) to row r: rewrites the key in ini_text.
// Returns false when nothing changed (at a limit, or an action row).
bool row_step(const MenuRow& r, const Config& c, int dir, std::string& ini_text);

// Sets key=value in INI text: replaces the first "key=" line, or appends one.
void set_ini_value(std::string& text, const std::string& key, const std::string& value);

// The current value of a key in INI text ("" when missing).
std::string get_ini_value(const std::string& text, const std::string& key);

// Simple menu cursor with wrap-around.
struct MenuCursor {
    int index = 0;
    void move(int dir, int count)
    {
        if (count <= 0) { index = 0; return; }
        index = ((index + dir) % count + count) % count;
    }
};

} // namespace tfp
