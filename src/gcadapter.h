#pragma once
// Reads the USB GameCube controller adapter and keeps a log for bug reports
#include <cstdint>
#include <string>

enum GcButton : uint16_t {
    GC_A = 0x0001, GC_B = 0x0002, GC_X = 0x0004, GC_Y = 0x0008,
    GC_LEFT = 0x0010, GC_RIGHT = 0x0020, GC_DOWN = 0x0040, GC_UP = 0x0080,
    GC_START = 0x0100, GC_Z = 0x0200, GC_R = 0x0400, GC_L = 0x0800,
    // Not real buttons, these stand for combinations
    GC_Z_START = 0x1000,        // Z + Start
    GC_L_R_START = 0x2000,      // L + R + Start
};

struct GcPad {
    bool connected;
    uint16_t hold;                              // from GcButton
    uint8_t stickX, stickY, cX, cY;             // about 128 in the middle, up and right are higher
    uint8_t triggerL, triggerR;
};

// A controller, ready to use
struct GcInput {
    uint32_t hold;                              // from GcButton
    float lx, ly, cx, cy;                       // -1 to 1
};

constexpr uint32_t GC_REPORT_SIZE = 37;

// Reads one report of the adapter. Returns false if it isn't one.
bool GcParse(const uint8_t *report, uint32_t size, GcPad (&pads)[4]);

// Newest state of a port (0 to 3). Returns false if there is no controller.
bool GcRead(int port, GcInput &input);
uint32_t GcReportCount();       // goes up with every report, to notice new data

void GcRumble(int port, bool on);   // needs the adapter's grey USB plug
void GcRumbleOff();                 // all ports

void GcReset();             // call when a game starts, before GcStart
void GcStart();
void GcStop();
void GcNote(const char *text);      // adds a line to the log. Only for literals without %
std::string GcStatus();             // one line for the config menu
bool GcSaveLog(const char *path, uint32_t titleId, const std::string &extra);
