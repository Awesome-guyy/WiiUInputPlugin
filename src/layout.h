#pragma once

#include <cstdint>

// Button layouts: which button on the real controller becomes which button in the game.
// The built-in layout is used unless a layout file from the SD card overrides it.

// One per section of a layout file
enum LayoutSection {
    LAYOUT_CLASSIC_SIDEWAYS, // [classic_sideways]
    LAYOUT_NUNCHUK_SIDEWAYS, // [nunchuk_sideways]
    LAYOUT_CLASSIC_PRO,      // [classic_pro]
    LAYOUT_NUNCHUK_PRO,      // [nunchuk_pro]
    LAYOUT_GAMEPAD_SIDEWAYS, // [gamepad_sideways]
    LAYOUT_GAMEPAD_PRO,      // [gamepad_pro]
    LAYOUT_GAMEPAD_CLASSIC,  // [gamepad_classic]
    LAYOUT_PRO_GAMEPAD,      // [pro_gamepad]
    LAYOUT_NUNCHUK_GAMEPAD,  // [nunchuk_gamepad]
    LAYOUT_GAMECUBE_SIDEWAYS, // [gamecube_sideways]
    LAYOUT_GAMECUBE_PRO,      // [gamecube_pro]
    LAYOUT_SECTION_COUNT
};

// Not a real button: set in LayoutConvert's result when a button mapped to SHAKE is held.
// Must be removed before the result is given to the game.
constexpr uint32_t LAYOUT_SHAKE = 0x40000000;

// LayoutLoad result when the file could not be opened
constexpr int LAYOUT_NOT_FOUND = -1;

// Go back to the built-in layout
void LayoutReset();

// Resets, then applies the file on top. Buttons the file does not mention keep the built-in mapping.
// Returns the number of lines that were skipped because of mistakes, or LAYOUT_NOT_FOUND.
int LayoutLoad(const char *path);

// Real buttons held -> game buttons held
uint32_t LayoutConvert(LayoutSection section, uint32_t held);
