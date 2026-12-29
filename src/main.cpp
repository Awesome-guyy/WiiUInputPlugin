#include <wups.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemIntegerRange.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <wups/config_api.h>
#include <padscore/wpad.h>
#include <padscore/kpad.h>
#include <vpad/input.h>
#include <coreinit/dynload.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include "board.h"
#include "controllerlog.h"
#include "gcadapter.h"
#include "layout.h"
#include "library.h"
#include "padscore_extra.h"
#include "presses.h"

WUPS_PLUGIN_NAME("WiiUInputPlugin");
WUPS_PLUGIN_DESCRIPTION("Use a Classic, Nunchuk, GamePad or GameCube controller as another controller. Based on gamepadtopro by capitalistspz");
WUPS_PLUGIN_VERSION("v1.6.0-debug");
WUPS_PLUGIN_AUTHOR("awesome, capitalistspz");
WUPS_PLUGIN_LICENSE("MIT");

WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("WiiUInputPlugin");

#define ENABLE_CONFIG_ID  "enabled"
#define CCMODE_CONFIG_ID  "ccmode"
#define NCMODE_CONFIG_ID  "ncmode"
#define LAYOUT_CONFIG_ID  "layout"
#define GPMODE_CONFIG_ID  "gpmode"
#define GPSLOT_CONFIG_ID  "gpslot"
#define PROMODE_CONFIG_ID "promode"
#define GCMODE_CONFIG_ID  "gcmode"
#define BOARD_CONFIG_ID   "boardmode"
#define BOARDFLIP_CONFIG_ID "boardflip"
#define BOARDSTRENGTH_CONFIG_ID "boardstrength"
#define BOARDSTYLE_CONFIG_ID "boardstyle"

#define PLUGIN_FOLDER "fs:/vol/external01/WiiUInputPlugin"
#define LAYOUT_FOLDER PLUGIN_FOLDER "/Layouts/"
#define GYRO_LOG_FILE PLUGIN_FOLDER "/gyro-log.txt"
#define CTL_LOG_FILE  PLUGIN_FOLDER "/controller-log.txt"
#define BOARD_LOG_FILE PLUGIN_FOLDER "/board-log.txt"
#define GC_LOG_FILE   PLUGIN_FOLDER "/gc-adapter-log.txt"

// What a controller acts as. Not every controller offers every mode, see the lists for the config menu.
enum Mode { MODE_OFF = 0, MODE_SIDEWAYS = 1, MODE_PRO = 2, MODE_CLASSIC = 3, MODE_GAMEPAD = 4 };

enum BoardMode { BOARD_OFF = 0, BOARD_GYRO = 1 };

// Settings (saved between sessions)
static bool pluginEnabled = true;
static int  ccMode = MODE_SIDEWAYS;   // Classic Controller
static int  ncMode = MODE_SIDEWAYS;   // Wii Remote + Nunchuk
static int  proMode = MODE_OFF;       // Pro Controller
static int  gpMode = MODE_OFF;        // GamePad
static int  gcMode = MODE_OFF;        // GameCube controllers on the USB adapter
static int  boardMode = 0;            // Balance Board, see BoardMode
static int  boardFlip = 0;            // 1 = flip left/right, 2 = flip up/down, 3 = both
static int  boardStrength = 100;      // in percent
static int  boardStyle = 0;           // 0 = leaning further does more, 1 = smooth, same speed in every direction
static int  boardEmpty[4] = {};       // what each sensor reads on an empty board, in 10 g, all 0 = not known
static int  gpSlot = 1;               // controller slot the GamePad takes over, from 1
static std::string layoutFile;        // file name inside LAYOUT_FOLDER, empty = built-in

static int layoutResult = 0;          // what LayoutLoad returned last

// While the config menu is open, pass real input through so the menu navigates normally
static bool configMenuOpen = false;

static uint32_t prevHold[7] = {};      // sideways remote state
static uint32_t prevProHold[7] = {};   // pro controller state

// Pro-mode format faking
static WPADDataFormat gameFormat[7] = {};
static bool formatForced[7] = {};

// GamePad state
static uint64_t titleId = 0;
static uint32_t prevGamepadHold = 0;
static VPADStatus lastGamepad = {};                 // newest sample
static WPADDataFormat gamepadFormat = WPAD_FMT_CORE; // format the game asked for

// GameCube controllers. Port 1 is controller slot 1 and so on.
constexpr int GC_PORTS = 4;
static WPADDataFormat gcFormat[GC_PORTS] = {};      // format the game asked for
static uint32_t prevGcHold[GC_PORTS] = {};
static uint32_t gcReportSeen[GC_PORTS] = {};
static bool gcResync[GC_PORTS] = {};                // take over what is held without reporting new presses
static std::atomic<uint32_t> gcProbes, gcKpadReads, gcWpadReads;    // for the log

// State of the controller that acts as the GamePad
struct SourceState {
    uint32_t hold;              // already converted to GamePad buttons
    float lx, ly, rx, ry;
    bool hasMotion;             // the fields below are only valid if this is set
    KPADVec3D acc;
    float accMagnitude, accVariation;
    KPADMplsGyroStatus gyro;
};
static SourceState source = {};
static int sourceChan = -1;             // its channel, -1 = none connected
static uint32_t prevMergedHold = 0;
static bool resyncMergedHold = true;    // take over what is held without reporting new presses

static bool kpadReady = false;          // has anyone started the controller library in this game?
static OSTime gameStartTime = 0;
static int gyroChan = -1;               // channel this plugin turned MotionPlus on for
static int gyroAttempts = 0;
static OSTime lastGyroAttempt = 0;

static std::atomic<bool> gyroStarted = false;   // has the library reacted to the last attempt?
static int gyroPlugIns = 0;             // attempts made because a Nunchuk was just plugged in
static int gyroLastExt = -1;            // extension of the last sample, to notice that

// What happened while starting the gyro, to find out why it fails. Saved to the SD card by the config menu.
struct GyroEvent {
    OSTime time;
    const char *what;
    int value;
};
static GyroEvent gyroLog[160];
static std::atomic<uint32_t> gyroLogCount = 0;       // when full, new events are dropped: the start is what matters

// Starts the controller library if the game doesn't do it. Runs in the game's GamePad reads.
static void StartLibrary();

static void LogGyro(const char *what, int value) {
    const uint32_t i = gyroLogCount.fetch_add(1);       // the library's callback runs on another thread
    if (i < std::size(gyroLog)) gyroLog[i] = {OSGetSystemTime(), what, value};
}

// Only logs if the value is different from last time
static void LogGyroChange(const char *what, int value, int &last) {
    if (value != last) LogGyro(what, value);
    last = value;
}

// How often the game (or the library itself) used functions that can turn MotionPlus off
static std::atomic<uint32_t> disableCalls, enableCalls, resetCalls, initCalls;

static int lastExt, lastFormat, lastMode, lastProbe, lastValid;

constexpr uint32_t KPAD_WAIT_MS = 5000;         // time a game gets to start the library itself
constexpr uint32_t GYRO_START_MS = 10000;       // time MotionPlus gets to start
constexpr uint32_t GYRO_REACT_MS = 1000;        // time the library gets to react to an attempt
constexpr uint32_t GYRO_REPLUG_MS = 3000;       // the Nunchuk may vanish for a moment while MotionPlus starts
constexpr int GYRO_MAX_ATTEMPTS = 5;
constexpr int GYRO_MAX_PLUG_INS = 6;            // in case turning it on makes the Nunchuk reconnect every time

constexpr float STICK_THRESHOLD = 0.5f;

// Fake shake: how hard (in g, added to each axis) and how often it changes direction
constexpr float SHAKE_STRENGTH = 2.5f;
constexpr uint32_t SHAKE_FLIP_MS = 33;

static bool ShouldConvert() {
    return pluginEnabled && !configMenuOpen;
}

static bool IsGame(uint64_t id) {
    return (id >> 32) == 0x00050000;
}

// Is the GamePad acting as another controller right now?
static bool GamepadConverted() {
    if (gpMode == MODE_OFF || !ShouldConvert() || !IsGame(titleId)) return false;
    // In games without Pro Controller support the GamePad stays a GamePad
    return gpMode != MODE_PRO || WPADIsEnabledURC();
}

// Super Smash Bros. reads the GameCube adapter itself (Japan, USA, Europe)
static bool UsesGcAdapter(uint64_t id) {
    return id == 0x0005000010110E00 || id == 0x0005000010144F00 || id == 0x0005000010145000;
}

// Starts or stops reading the GameCube adapter, depending on the settings
static void UpdateGcAdapter() {
    for (bool &resync : gcResync) resync = true;
    if (!IsGame(titleId)) return;
    if (gcMode == MODE_OFF || !pluginEnabled) {
        GcNote("GameCube controllers are switched off");
        GcStop();
    } else if (UsesGcAdapter(titleId)) {
        GcNote("not started, this game uses the adapter itself");
    } else {
        GcNote(gcMode == MODE_PRO ? "mode: Pro Controller" : "mode: Sideways Remote");
        GcStart();
    }
}

// Is this the controller slot the GamePad has taken over?
static bool IsGamepadChan(int chan) {
    return chan == gpSlot - 1 && GamepadConverted();
}

// The original function, needed before the hook further down
extern WPADError (*real_WPADProbe)(WPADChan, WPADExtensionType *) __attribute__((section(".data")));

extern WPADError (*real_WPADSetDataFormat)(WPADChan, WPADDataFormat) __attribute__((section(".data")));
extern void (*real_WPADRead)(WPADChan, void *) __attribute__((section(".data")));
extern int32_t (*real_KPADReadEx)(KPADChan, KPADStatus *, uint32_t, KPADError *) __attribute__((section(".data")));
extern WPADDataFormat (*real_WPADGetDataFormat)(WPADChan) __attribute__((section(".data")));

static bool HasRealController(int chan) {
    WPADExtensionType ext;
    return real_WPADProbe((WPADChan) chan, &ext) != WPAD_ERROR_NO_CONTROLLER;
}

// Does a GameCube controller act as the controller in this slot? Real controllers come first.
static bool IsGcChan(int chan) {
    if (gcMode == MODE_OFF || chan < 0 || chan >= GC_PORTS || !ShouldConvert() || !IsGame(titleId)) return false;
    if (gcMode == MODE_PRO && !WPADIsEnabledURC()) return false;
    GcInput unused;
    return GcRead(chan, unused) && !IsGamepadChan(chan) && !HasRealController(chan);
}

// The Balance Board is always hidden from the game while the plugin uses it
static int boardChan = -1;              // its channel, -1 = not connected

static bool BoardEnabled() { return pluginEnabled && boardMode != BOARD_OFF && IsGame(titleId); }
static bool IsBoardChan(int chan) { return chan >= 0 && chan == boardChan && BoardEnabled(); }

// Games without Wii Remote support (like The Wind Waker HD) can switch remotes off, and then the console
// disconnects them. That must not happen while remotes act as a controller such a game does support.
static bool remotesOff = false;         // did the game switch them off?
static bool remotesKeptOn = false;      // did the plugin ignore that?

extern void (*real_WPADEnableWiiRemote)(BOOL) __attribute__((section(".data")));

static bool NeedsRemotes() {
    return pluginEnabled && IsGame(titleId) && (ccMode == MODE_PRO || ncMode == MODE_PRO || ncMode == MODE_GAMEPAD
                                                || boardMode != BOARD_OFF);
}

// Applies changed settings while a game is running
static void UpdateRemotes() {
    if (!remotesOff || NeedsRemotes() == remotesKeptOn) return;
    remotesKeptOn = !remotesKeptOn;
    real_WPADEnableWiiRemote(remotesKeptOn);
}

// Games that turn on MotionPlus see these extensions under a different type
static bool IsClassic(uint8_t ext) { return ext == WPAD_EXT_CLASSIC || ext == WPAD_EXT_MPLUS_CLASSIC; }
static bool IsNunchuk(uint8_t ext) { return ext == WPAD_EXT_NUNCHUK || ext == WPAD_EXT_MPLUS_NUNCHUK; }

static void LoadLayout() {
    if (layoutFile.empty()) {
        LayoutReset();
        layoutResult = 0;
    } else {
        layoutResult = LayoutLoad((LAYOUT_FOLDER + layoutFile).c_str());
    }
}

// Which Pro-mode substitute (if any) applies to this extension type?
// Returns true and sets realFormat to what the hardware must really send.
static bool ProSubstitute(WPADExtensionType ext, WPADDataFormat &realFormat) {
    if (!ShouldConvert()) return false;
    if (ext == WPAD_EXT_CLASSIC && ccMode == MODE_PRO) { realFormat = WPAD_FMT_CLASSIC; return true; }
    if (ext == WPAD_EXT_NUNCHUK && ncMode == MODE_PRO) { realFormat = WPAD_FMT_NUNCHUK; return true; }
    return false;
}

static bool LooseButtons(int chan) {
    return KPADGetButtonProcMode((KPADChan) chan) == KPAD_BUTTON_PROC_MODE_LOOSE;
}

// Stick -> sideways D-pad bits
static uint32_t StickToDpad(float x, float y) {
    uint32_t out = 0;
    if (y >  STICK_THRESHOLD) out |= WPAD_BUTTON_RIGHT; // stick up
    if (y < -STICK_THRESHOLD) out |= WPAD_BUTTON_LEFT;  // stick down
    if (x < -STICK_THRESHOLD) out |= WPAD_BUTTON_UP;    // stick left
    if (x >  STICK_THRESHOLD) out |= WPAD_BUTTON_DOWN;  // stick right
    return out;
}

static uint32_t SidewaysFromClassic(const KPADStatus &k) {
    const uint32_t c = k.classic.hold;

    // The remote's own + / - / HOME keep working. If + or - is held on the Classic Controller,
    // the layout alone decides what it does.
    uint32_t out = k.hold & (WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS | WPAD_BUTTON_HOME);
    if (c & WPAD_CLASSIC_BUTTON_PLUS)  out &= ~WPAD_BUTTON_PLUS;
    if (c & WPAD_CLASSIC_BUTTON_MINUS) out &= ~WPAD_BUTTON_MINUS;

    out |= LayoutConvert(LAYOUT_CLASSIC_SIDEWAYS, c);
    out |= StickToDpad(k.classic.leftStick.x, k.classic.leftStick.y);
    return out;
}

static uint32_t SidewaysFromNunchuk(const KPADStatus &k) {
    // k.hold has the remote's buttons, plus C and Z from the Nunchuk
    return (k.hold & WPAD_BUTTON_HOME)
         | LayoutConvert(LAYOUT_NUNCHUK_SIDEWAYS, k.hold)
         | StickToDpad(k.nunchuk.stick.x, k.nunchuk.stick.y);
}

// Makes motion data look like the remote is being shaken
static void ShakeAcc(KPADVec3D &acc) {
    const bool flip = (OSTicksToMilliseconds(OSGetSystemTime()) / SHAKE_FLIP_MS) & 1;
    const float s = flip ? SHAKE_STRENGTH : -SHAKE_STRENGTH;
    acc.x += s;
    acc.y += s;
    acc.z += s;
}

// Writes the buttons of a sideways remote, and shakes it if asked to
static void WriteRemoteButtons(KPADStatus &k, uint32_t hold, uint32_t prev) {
    if (hold & LAYOUT_SHAKE) {
        ShakeAcc(k.acc);
        k.accMagnitude = sqrtf(k.acc.x * k.acc.x + k.acc.y * k.acc.y + k.acc.z * k.acc.z);
        k.accVariation = 2.0f * SHAKE_STRENGTH;
    }
    hold &= ~LAYOUT_SHAKE;
    prev &= ~LAYOUT_SHAKE;

    k.hold    = hold;
    k.trigger = hold & ~prev;
    k.release = ~hold & prev;
}

// Rewrites the sample as a Wii Remote with nothing plugged in
static void WriteSidewaysSample(KPADStatus &k, uint32_t hold, uint32_t prev) {
    WriteRemoteButtons(k, hold, prev);

    if (k.extensionType == WPAD_EXT_MPLUS_CLASSIC || k.extensionType == WPAD_EXT_MPLUS_NUNCHUK) {
        k.extensionType = WPAD_EXT_MPLUS;   // the format is already the MotionPlus one
        return;
    }
    k.extensionType = WPAD_EXT_CORE;
    // Same format minus the extension, so games still know whether there is motion data
    switch (k.format) {
        case WPAD_FMT_CLASSIC_ACC:
        case WPAD_FMT_NUNCHUK_ACC:
            k.format = WPAD_FMT_CORE_ACC;
            break;
        case WPAD_FMT_CLASSIC_ACC_DPD:
        case WPAD_FMT_NUNCHUK_ACC_DPD:
            k.format = WPAD_FMT_CORE_ACC_DPD;
            break;
        default:
            k.format = WPAD_FMT_CORE;
            break;
    }
}

// A Pro Controller's buttons and sticks
struct ProInput {
    uint32_t hold;
    float lx, ly, rx, ry;
};

// Digital stick directions (menus use these)
static uint32_t StickEmulation(const ProInput &in) {
    uint32_t p = 0;
    if (in.lx < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_LEFT;
    if (in.lx >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_RIGHT;
    if (in.ly < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_DOWN;
    if (in.ly >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_UP;
    if (in.rx < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_LEFT;
    if (in.rx >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_RIGHT;
    if (in.ry < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_DOWN;
    if (in.ry >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_UP;
    return p;
}

static ProInput ProFromClassic(const KPADStatus &k) {
    const uint32_t c = k.classic.hold;
    ProInput in = {LayoutConvert(LAYOUT_CLASSIC_PRO, c),
                   k.classic.leftStick.x, k.classic.leftStick.y,
                   k.classic.rightStick.x, k.classic.rightStick.y};
    if ((c & WPAD_CLASSIC_BUTTON_HOME) || (k.hold & WPAD_BUTTON_HOME)) in.hold |= WPAD_PRO_BUTTON_HOME;
    in.hold |= StickEmulation(in);
    return in;
}

static ProInput ProFromNunchuk(const KPADStatus &k) {
    ProInput in = {LayoutConvert(LAYOUT_NUNCHUK_PRO, k.hold),
                   k.nunchuk.stick.x, k.nunchuk.stick.y, 0.0f, 0.0f};
    if (k.hold & WPAD_BUTTON_HOME) in.hold |= WPAD_PRO_BUTTON_HOME;
    in.hold |= StickEmulation(in);
    return in;
}

// Rewrites the sample as a Pro Controller
static void WriteProSample(KPADStatus &k, const ProInput &in, uint32_t prev) {
    memset(&k, 0, sizeof(KPADStatus));
    k.pro.hold    = in.hold;
    k.pro.trigger = in.hold & ~prev;
    k.pro.release = ~in.hold & prev;
    k.pro.leftStick.x  = in.lx;
    k.pro.leftStick.y  = in.ly;
    k.pro.rightStick.x = in.rx;
    k.pro.rightStick.y = in.ry;
    k.extensionType = WPAD_EXT_PRO_CONTROLLER;
    k.format        = WPAD_FMT_PRO_CONTROLLER;
    k.error         = KPAD_ERROR_OK;
}

// ---- GamePad ----

static WPADExtensionType ExtensionOf(int mode) {
    if (mode == MODE_PRO)     return WPAD_EXT_PRO_CONTROLLER;
    if (mode == MODE_CLASSIC) return WPAD_EXT_CLASSIC;
    return WPAD_EXT_CORE;
}

// The format the game asked for, if it fits the controller this mode acts as
static WPADDataFormat FormatOf(int mode, WPADDataFormat asked) {
    if (mode == MODE_PRO) return WPAD_FMT_PRO_CONTROLLER;
    if (mode == MODE_CLASSIC) {
        const bool fits = asked >= WPAD_FMT_CLASSIC && asked <= WPAD_FMT_CLASSIC_ACC_DPD;
        return fits ? asked : WPAD_FMT_CLASSIC_ACC_DPD;
    }
    const bool fits = asked <= WPAD_FMT_CORE_ACC_DPD || asked == WPAD_FMT_CORE_ACC_DPD_FULL;
    return fits ? asked : WPAD_FMT_CORE_ACC_DPD;
}

static WPADExtensionType GamepadExtension() { return ExtensionOf(gpMode); }
static WPADDataFormat GamepadFormat() { return FormatOf(gpMode, gamepadFormat); }

// GamePad buttons -> buttons of the controller it acts as
static uint32_t GamepadHold(const VPADStatus &v) {
    const bool home = v.hold & VPAD_BUTTON_HOME;
    const float lx = v.leftStick.x, ly = v.leftStick.y;
    const float rx = v.rightStick.x, ry = v.rightStick.y;
    uint32_t out;

    switch (gpMode) {
        case MODE_PRO:
            out = LayoutConvert(LAYOUT_GAMEPAD_PRO, v.hold) | StickEmulation({0, lx, ly, rx, ry});
            if (home) out |= WPAD_PRO_BUTTON_HOME;
            return out;
        case MODE_CLASSIC:
            out = LayoutConvert(LAYOUT_GAMEPAD_CLASSIC, v.hold);
            if (home) out |= WPAD_CLASSIC_BUTTON_HOME;
            if (lx < -STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_L_EMULATION_LEFT;
            if (lx >  STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_L_EMULATION_RIGHT;
            if (ly < -STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_L_EMULATION_DOWN;
            if (ly >  STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_L_EMULATION_UP;
            if (rx < -STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_R_EMULATION_LEFT;
            if (rx >  STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_R_EMULATION_RIGHT;
            if (ry < -STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_R_EMULATION_DOWN;
            if (ry >  STICK_THRESHOLD) out |= WPAD_CLASSIC_STICK_R_EMULATION_UP;
            return out;
        case MODE_SIDEWAYS:
            out = LayoutConvert(LAYOUT_GAMEPAD_SIDEWAYS, v.hold) | StickToDpad(lx, ly);
            if (home) out |= WPAD_BUTTON_HOME;
            return out;
        default:
            return 0;
    }
}

// Some versions of wut misspell this field, so accept both names
template<typename T>
static auto &GamepadMotion(T &v) {
    if constexpr (requires { v.accelerometer; }) {
        return v.accelerometer;
    } else {
        return v.accelorometer;
    }
}

// The GamePad's motion data as a remote held sideways would measure it:
// the remote's front points to the left, and its right side away from the player
static KPADVec3D GamepadAccAsSideways(const VPADStatus &v) {
    const auto &a = GamepadMotion(v).acc;
    return {-a.z, a.y, a.x};
}

// Writes a GamePad sample the way KPADRead would report the controller it acts as
static void WriteGamepadSample(KPADStatus &k, const VPADStatus &v, uint32_t hold, uint32_t prev) {
    if (gpMode == MODE_PRO) {
        WriteProSample(k, {hold, v.leftStick.x, v.leftStick.y, v.rightStick.x, v.rightStick.y}, prev);
        return;
    }

    memset(&k, 0, sizeof(KPADStatus));
    k.extensionType = GamepadExtension();
    k.format        = GamepadFormat();
    k.error         = KPAD_ERROR_OK;

    if (gpMode == MODE_CLASSIC) {
        k.acc.y        = -1.0f;     // a remote lying flat on a table
        k.accMagnitude = 1.0f;
        // Real Classic Controllers report HOME on the remote as well
        if (hold & WPAD_CLASSIC_BUTTON_HOME) k.hold = WPAD_BUTTON_HOME;
        const uint32_t prevCore = (prev & WPAD_CLASSIC_BUTTON_HOME) ? WPAD_BUTTON_HOME : 0;
        k.trigger = k.hold & ~prevCore;
        k.release = ~k.hold & prevCore;

        k.classic.hold    = hold;
        k.classic.trigger = hold & ~prev;
        k.classic.release = ~hold & prev;
        k.classic.leftStick.x  = v.leftStick.x;
        k.classic.leftStick.y  = v.leftStick.y;
        k.classic.rightStick.x = v.rightStick.x;
        k.classic.rightStick.y = v.rightStick.y;
        k.classic.leftTrigger  = (hold & WPAD_CLASSIC_BUTTON_L) ? 1.0f : 0.0f;
        k.classic.rightTrigger = (hold & WPAD_CLASSIC_BUTTON_R) ? 1.0f : 0.0f;
        return;
    }

    k.acc          = GamepadAccAsSideways(v);
    k.accMagnitude = GamepadMotion(v).magnitude;
    k.accVariation = GamepadMotion(v).variation;
    WriteRemoteButtons(k, hold, prev);
}

// Stick position (-1 to 1) in the units WPADRead uses
static int16_t RawStick(float value, int max) {
    return (int16_t) (std::clamp(value, -1.0f, 1.0f) * (float) max);
}

static int16_t RawAcc(float g) {
    constexpr float UNITS_PER_G = 100.0f;   // roughly what a real remote reports
    return (int16_t) std::clamp(g * UNITS_PER_G, -512.0f, 511.0f);
}

static void WriteRawPro(void *buffer, const ProInput &in) {
    auto *w = (WPADStatusProController *) buffer;
    memset(w, 0, sizeof(*w));
    w->buttons = in.hold;
    w->leftStick.x  = RawStick(in.lx, 2047);
    w->leftStick.y  = RawStick(in.ly, 2047);
    w->rightStick.x = RawStick(in.rx, 2047);
    w->rightStick.y = RawStick(in.ry, 2047);
}

static void WriteRawRemote(void *buffer, uint32_t hold, KPADVec3D acc) {
    auto *w = (WPADStatus *) buffer;
    memset(w, 0, sizeof(*w));
    if (hold & LAYOUT_SHAKE) ShakeAcc(acc);
    w->buttons = (uint16_t) hold;       // also drops LAYOUT_SHAKE
    w->acc.x = RawAcc(acc.x);
    w->acc.y = RawAcc(acc.y);
    w->acc.z = RawAcc(acc.z);
}

// Same, but the way WPADRead would report it (some games use that instead of KPADRead)
static void WriteRawGamepadSample(void *buffer, const VPADStatus &v) {
    const uint32_t hold = GamepadHold(v);

    if (gpMode == MODE_PRO) {
        WriteRawPro(buffer, {hold, v.leftStick.x, v.leftStick.y, v.rightStick.x, v.rightStick.y});
    } else if (gpMode == MODE_CLASSIC) {
        auto *w = (WPADStatusClassic *) buffer;
        memset(w, 0, sizeof(*w));
        if (hold & WPAD_CLASSIC_BUTTON_HOME) w->core.buttons = WPAD_BUTTON_HOME;
        w->core.acc.y = RawAcc(-1.0f);
        w->buttons = (uint16_t) hold;       // the stick directions above bit 15 don't exist here
        w->leftStick.x  = RawStick(v.leftStick.x, 511);
        w->leftStick.y  = RawStick(v.leftStick.y, 511);
        w->rightStick.x = RawStick(v.rightStick.x, 511);
        w->rightStick.y = RawStick(v.rightStick.y, 511);
        w->leftTrigger  = (hold & WPAD_CLASSIC_BUTTON_L) ? 255 : 0;
        w->rightTrigger = (hold & WPAD_CLASSIC_BUTTON_R) ? 255 : 0;
    } else {
        WriteRawRemote(buffer, hold, GamepadAccAsSideways(v));
    }

    // All three start with the same core part
    auto *core = (WPADStatus *) buffer;
    core->extensionType = GamepadExtension();
    core->error = 0;
}

// ---- GameCube controllers ----

constexpr KPADVec3D ACC_LYING_FLAT = {0.0f, -1.0f, 0.0f};    // a remote on a table

static ProInput GcConvert(const GcInput &in) {
    const bool home = in.hold & GC_L_R_START;
    if (gcMode == MODE_PRO) {
        ProInput out = {LayoutConvert(LAYOUT_GAMECUBE_PRO, in.hold), in.lx, in.ly, in.cx, in.cy};
        if (home) out.hold |= WPAD_PRO_BUTTON_HOME;
        out.hold |= StickEmulation(out);
        return out;
    }
    uint32_t hold = LayoutConvert(LAYOUT_GAMECUBE_SIDEWAYS, in.hold) | StickToDpad(in.lx, in.ly);
    if (home) hold |= WPAD_BUTTON_HOME;
    return {hold, 0.0f, 0.0f, 0.0f, 0.0f};
}

// KPADReadEx for a GameCube controller
static int32_t ReadGc(int chan, KPADStatus *data, uint32_t size, KPADError *err) {
    static std::mutex mutex;
    auto lock = std::scoped_lock(mutex);

    KPADError unused;
    if (!err) err = &unused;
    *err = KPAD_ERROR_NO_SAMPLES;

    GcInput in;
    const uint32_t report = GcReportCount();
    if (!data || size == 0 || !GcRead(chan, in) || report == gcReportSeen[chan]) return 0;
    gcReportSeen[chan] = report;

    const ProInput out = GcConvert(in);
    if (gcResync[chan]) prevGcHold[chan] = out.hold;
    gcResync[chan] = false;

    KPADStatus &k = data[0];
    if (gcMode == MODE_PRO) {
        WriteProSample(k, out, prevGcHold[chan]);
    } else {
        memset(&k, 0, sizeof(k));
        k.extensionType = ExtensionOf(gcMode);
        k.format        = FormatOf(gcMode, gcFormat[chan]);
        k.error         = KPAD_ERROR_OK;
        k.acc           = ACC_LYING_FLAT;
        k.accMagnitude  = 1.0f;
        WriteRemoteButtons(k, out.hold, prevGcHold[chan]);
    }
    prevGcHold[chan] = out.hold;
    *err = KPAD_ERROR_OK;
    return 1;
}

// WPADRead for a GameCube controller
static void ReadRawGc(int chan, void *buffer) {
    GcInput in = {};
    GcRead(chan, in);
    const ProInput out = GcConvert(in);
    if (gcMode == MODE_PRO) WriteRawPro(buffer, out);
    else                    WriteRawRemote(buffer, out.hold, ACC_LYING_FLAT);

    auto *core = (WPADStatus *) buffer;
    core->extensionType = ExtensionOf(gcMode);
}

// Why a GameCube controller may not work in the game, one line for the config menu. Empty if all is well.
static std::string GcProblem() {
    if (UsesGcAdapter(titleId)) return "GC: this game uses the adapter itself";
    if (!kpadReady) return "";
    if (gcMode == MODE_PRO && !WPADIsEnabledURC()) return "GC: no Pro Controllers in this game, try Sideways";
    for (int port = 0; port < GC_PORTS; ++port) {
        GcInput unused;
        if (GcRead(port, unused) && HasRealController(port)) {
            return "GC port " + std::to_string(port + 1) + ": slot taken by another controller";
        }
    }
    return "";
}

static void SaveGcLog() {
    mkdir(PLUGIN_FOLDER, 0777);
    const std::string problem = GcProblem();
    std::string probes;     // -1 = no real controller in that slot
    for (int chan = 0; chan < GC_PORTS && kpadReady; ++chan) {
        WPADExtensionType ext;
        probes += " " + std::to_string((int) real_WPADProbe((WPADChan) chan, &ext));
    }
    GcSaveLog(GC_LOG_FILE, (uint32_t) titleId,
              "calls by the game: probe " + std::to_string(gcProbes) + ", KPAD read " + std::to_string(gcKpadReads)
              + ", WPAD read " + std::to_string(gcWpadReads) + "\nreal controllers:" + probes + "\nproblem: " + (problem.empty() ? "none" : problem));
}

// ---- Other controllers as the GamePad (experimental) ----

static bool SourceWanted() {
    return (proMode == MODE_GAMEPAD || ncMode == MODE_GAMEPAD) && ShouldConvert() && IsGame(titleId);
}

// Is this controller hidden from the game because it acts as the GamePad?
static bool IsSourceChan(int chan) {
    return chan == sourceChan && SourceWanted();
}

static bool IsSourceExtension(uint8_t ext) {
    return (ext == WPAD_EXT_PRO_CONTROLLER && proMode == MODE_GAMEPAD) || (IsNunchuk(ext) && ncMode == MODE_GAMEPAD);
}

static bool MsPassedSince(OSTime start, uint32_t ms) {
    return OSGetSystemTime() - start >= (OSTime) OSMillisecondsToTicks(ms);
}

static uint32_t GamepadStickEmulation(float lx, float ly, float rx, float ry) {
    uint32_t v = 0;
    if (lx < -STICK_THRESHOLD) v |= VPAD_STICK_L_EMULATION_LEFT;
    if (lx >  STICK_THRESHOLD) v |= VPAD_STICK_L_EMULATION_RIGHT;
    if (ly < -STICK_THRESHOLD) v |= VPAD_STICK_L_EMULATION_DOWN;
    if (ly >  STICK_THRESHOLD) v |= VPAD_STICK_L_EMULATION_UP;
    if (rx < -STICK_THRESHOLD) v |= VPAD_STICK_R_EMULATION_LEFT;
    if (rx >  STICK_THRESHOLD) v |= VPAD_STICK_R_EMULATION_RIGHT;
    if (ry < -STICK_THRESHOLD) v |= VPAD_STICK_R_EMULATION_DOWN;
    if (ry >  STICK_THRESHOLD) v |= VPAD_STICK_R_EMULATION_UP;
    return v;
}

static SourceState SourceFromSample(const KPADStatus &k) {
    SourceState s = {};
    if (k.extensionType == WPAD_EXT_PRO_CONTROLLER) {
        s.hold = LayoutConvert(LAYOUT_PRO_GAMEPAD, k.pro.hold);
        if (k.pro.hold & WPAD_PRO_BUTTON_HOME) s.hold |= VPAD_BUTTON_HOME;
        s.lx = k.pro.leftStick.x;
        s.ly = k.pro.leftStick.y;
        s.rx = k.pro.rightStick.x;
        s.ry = k.pro.rightStick.y;
    } else {
        s.hold = LayoutConvert(LAYOUT_NUNCHUK_GAMEPAD, k.hold);
        if (k.hold & WPAD_BUTTON_HOME) s.hold |= VPAD_BUTTON_HOME;
        if (IsNunchuk(k.extensionType)) {
            s.lx = k.nunchuk.stick.x;
            s.ly = k.nunchuk.stick.y;
        }
    }
    s.hold |= GamepadStickEmulation(s.lx, s.ly, s.rx, s.ry);

    // The library leaves everything at zero if it could not calculate anything
    const KPADVec3D &up = k.mplus.dir.y;
    const bool gyroValid = up.x != 0.0f || up.y != 0.0f || up.z != 0.0f;

    // Pointing the remote at the TV equals holding the GamePad flat with its top edge towards the TV.
    // Both use the same axes and units then, so the values can be copied as they are.
    if (gyroValid && (k.extensionType == WPAD_EXT_MPLUS_NUNCHUK || k.extensionType == WPAD_EXT_MPLUS)) {
        s.hasMotion    = true;
        s.acc          = k.acc;
        s.accMagnitude = k.accMagnitude;
        s.accVariation = k.accVariation;
        s.gyro         = k.mplus;
    }
    return s;
}

// The original functions, for this plugin's own calls (the hooks are further down)
extern void (*real_KPADEnableMpls)(KPADChan, KPADMplsMode) __attribute__((section(".data")));
extern void (*real_KPADDisableMpls)(KPADChan) __attribute__((section(".data")));
extern void (*real_KPADReset)() __attribute__((section(".data")));

static void GyroCallback(KPADChan, KPADControlMplsStatus status) {
    LogGyro("library callback", status);
    gyroStarted = status >= 0;      // negative: failed
}

static void GyroDirectCallback(WPADChan, WPADError status) {
    LogGyro("direct callback", status);
}

// Is MotionPlus still starting on this channel? The remote reports other extension types meanwhile.
static bool GyroStarting(int chan) {
    return chan == gyroChan && gyroAttempts > 0 && !MsPassedSince(lastGyroAttempt, gyroStarted ? GYRO_START_MS : GYRO_REACT_MS);
}

// Games made for the GamePad never turn on MotionPlus, so do it for them.
// Call this for every sample without gyro data.
static void EnableGyro(int chan) {
    if (GyroStarting(chan)) return;
    if (gyroAttempts >= GYRO_MAX_ATTEMPTS) {
        // Probably a remote without MotionPlus. Turn it off again so that the Nunchuk surely works.
        if (gyroChan >= 0) real_KPADDisableMpls((KPADChan) gyroChan);
        gyroChan = -1;
        return;
    }

    // Without this memory the library does not calculate any gyro data. It is kept for later games.
    static void *workArea = nullptr;
    if (!workArea) {
        const uint32_t size = KPADGetMplsWorkSize();
        LogGyro("work area size", (int) size);
        workArea = memalign(0x40, std::max<uint32_t>(size, 0x40));
        if (!workArea) LogGyro("out of memory", 0);
    }

    // The plain way is enough in Splatoon now that the game can't undo it. The others are for other games.
    // Asking for the Nunchuk as well is enough: the gyro starts alone and the Nunchuk follows by itself.
    ++gyroAttempts;
    LogGyro("attempt", gyroAttempts);
    if (gyroAttempts == 1) LogGyro("MotionPlus built in", WPADIsMplsIntegrated((WPADChan) chan));
    if (workArea) KPADSetMplsWorkarea(workArea);
    KPADSetControlMplsCallback((KPADChan) chan, GyroCallback);

    gyroChan = chan;
    gyroStarted = false;
    lastGyroAttempt = OSGetSystemTime();
    switch (gyroAttempts) {
        case 2: KPADEnableDPD((KPADChan) chan); break;                              // pointer on first
        case 3: WPADSetDataFormat((WPADChan) chan, WPAD_FMT_CORE_ACC_DPD); break;   // like without a Nunchuk
        case 4: real_KPADReset(); break;
        default: break;
    }
    if (gyroAttempts < GYRO_MAX_ATTEMPTS) {
        real_KPADEnableMpls((KPADChan) chan, WPAD_MPLS_MODE_MPLS_NUNCHUK);
    } else {
        // Skip KPAD and ask the lower level library
        gyroStarted = true;
        WPADiControlMpls((WPADChan) chan, WPAD_MPLS_MODE_MPLS_NUNCHUK, GyroDirectCallback);
    }
}

// Start over with new attempts when a Nunchuk is plugged in
static void NoticeNunchuk(int ext) {
    const bool pluggedIn = ext == WPAD_EXT_NUNCHUK && gyroLastExt != WPAD_EXT_NUNCHUK;
    gyroLastExt = ext;
    if (!pluggedIn || gyroPlugIns >= GYRO_MAX_PLUG_INS) return;
    if (gyroStarted && !MsPassedSince(lastGyroAttempt, GYRO_REPLUG_MS)) return;
    ++gyroPlugIns;
    gyroAttempts = 0;
    LogGyro("Nunchuk plugged in", gyroPlugIns);
}

// One line for the config menu
static std::string SourceStatus() {
    if (!pluginEnabled)     return "Status: plugin is off";
    if (!IsGame(titleId))   return "Status: start a game first";
    if (sourceChan < 0)     return "Status: no controller to use as GamePad";
    if (source.hasMotion)   return "Status: controller connected, gyro works";
    if (ncMode != MODE_GAMEPAD) return "Status: controller connected";
    if (gyroAttempts >= GYRO_MAX_ATTEMPTS && !GyroStarting(gyroChan)) return "Status: controller connected, no gyro. Replug the Nunchuk";
    return "Status: controller connected, gyro attempt " + std::to_string(gyroAttempts) + " of " + std::to_string(GYRO_MAX_ATTEMPTS);
}

static void SaveGyroLog() {
    if (gyroLogCount == 0) return;
    mkdir(PLUGIN_FOLDER, 0777);
    FILE *file = fopen(GYRO_LOG_FILE, "w");
    if (!file) return;
    fprintf(file, "WiiUInputPlugin gyro log, game %08X\n%s\n", (unsigned) titleId, SourceStatus().c_str());
    fprintf(file, "calls by the game: disable %u, enable %u, reset %u, init %u\n",
            (unsigned) disableCalls, (unsigned) enableCalls, (unsigned) resetCalls, (unsigned) initCalls);
    for (uint32_t i = 0; i < std::min<uint32_t>(gyroLogCount, std::size(gyroLog)); ++i) {
        const int ms = (int) OSTicksToMilliseconds(gyroLog[i].time - gameStartTime);
        fprintf(file, "%d.%03d s  %s: %d\n", ms / 1000, ms % 1000, gyroLog[i].what, gyroLog[i].value);
    }
    fclose(file);
}

// ---- Balance Board ----

struct BoardSample {
    OSTime time;
    float kg[BOARD_SENSORS];
    uint16_t raw[BOARD_SENSORS];
    float leanX, leanY, pitch, yaw;
    char source;                        // where the weight came from: W = WBCRead, R = raw values, - = nowhere
    int16_t wbcResult;
    int8_t temperature;
    uint8_t battery;
};
static BoardSample boardSamples[600];   // the newest ones, 5 per second
static uint32_t boardSampleCount = 0;

struct BoardEvent {
    OSTime time;
    const char *what;
    int value;
};
static BoardEvent boardEvents[100];
static std::atomic<uint32_t> boardEventCount = 0;

static OSTime boardFoundTime = 0, boardUpdateTime = 0, boardSampleTime = 0;
static int boardLastProbe[7];
static int boardLastFormat = -1;
static bool boardWoken = false, boardFormatSet = false;
static BoardRawScale boardScale;
static BoardEmpty boardOffsets;         // kept between games, it hardly changes
static GyroCheck gyroCheck;
static VPADStatus boardRealPad = {};    // the real GamePad's newest sample, for the log
static OSTime boardRealPadTime = 0;

static void LogBoard(const char *what, int value) {
    const uint32_t i = boardEventCount.fetch_add(1);    // also called by the library's callback
    if (i < std::size(boardEvents)) boardEvents[i] = {OSGetSystemTime(), what, value};
}

static bool BoardWanted() {
    return BoardEnabled() && ShouldConvert() && !GamepadConverted();
}

// Most games never allow Balance Boards, so the library would turn it away
static void AllowBoard() {
    if (!BoardEnabled() || WPADIsEnabledWBC()) return;
    // wut declares it without a parameter, but the similar functions for other controllers have one.
    // If this one doesn't, it is ignored.
    ((void (*)(BOOL)) WPADEnableWBC)(TRUE);
    LogBoard("allowed Balance Boards, now", WPADIsEnabledWBC());
}

static void BoardCommandDone(WPADChan, WPADError status) {
    LogBoard("switch-on command done, result", status);
}

static void ForgetBoard() {
    boardChan = -1;
    boardLastFormat = -1;
    boardWoken = boardFormatSet = false;
    boardScale = {};
    BoardReset();
}

static void FindBoard() {
    int found = -1;
    for (int chan = 0; chan < 7; ++chan) {
        WPADExtensionType ext = WPAD_EXT_DEV_NOT_FOUND;
        const int result = real_WPADProbe((WPADChan) chan, &ext);
        if (result == WPAD_ERROR_NOT_READY) {
            if (chan == boardChan) found = chan;        // only busy for a moment
            continue;
        }
        const int shown = result == 0 ? (int) ext : result;
        if (shown != boardLastProbe[chan]) {
            boardLastProbe[chan] = shown;
            LogBoard("controller slot changed (slot * 1000 + type, -1 = empty)", chan * 1000 + shown);
        }
        if (result == 0 && ext == WPAD_EXT_BALANCE_BOARD && found < 0) found = chan;
    }
    if (found == boardChan) return;
    ForgetBoard();
    boardChan = found;
    boardFoundTime = OSGetSystemTime();
    LogBoard(found >= 0 ? "Balance Board found, channel" : "Balance Board gone", found);
}

static bool UsableWeights(const double (&kg)[BOARD_SENSORS]) {
    bool any = false;
    for (double value : kg) {
        if (!std::isfinite(value) || std::fabs(value) > 300.0) return false;
        any |= value != 0.0;
    }
    return any;
}

// Reads the board and turns it into motion data
static void UpdateBoard() {
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;    // the game may read the GamePad from several threads
    if (busy.test_and_set()) return;

    StartLibrary();
    if (kpadReady) {
        AllowBoard();
        FindBoard();
    }

    WPADExtensionType ext;
    const OSTime now = OSGetSystemTime();
    if (boardChan >= 0 && real_WPADProbe((WPADChan) boardChan, &ext) == 0 && ext == WPAD_EXT_BALANCE_BOARD) {
        const WPADChan chan = (WPADChan) boardChan;
        const int format = real_WPADGetDataFormat(chan);
        if (format != boardLastFormat) LogBoard("data format", format);
        boardLastFormat = format;

        BoardSample sample = {};
        sample.time = now;
        sample.source = '-';
        double kg[BOARD_SENSORS] = {};

        // From WBCRead, or from the raw values if that fails. KPADRead has weights too, but always with an error.
        double wbcKg[BOARD_SENSORS] = {}, rawKg[BOARD_SENSORS] = {};
        int wbcResult = -999;
        bool rawUsable = false;
        if (format == WPAD_FMT_BALANCE_BOARD) {
            alignas(32) static union {
                WPADStatusBalanceBoard status;
                uint8_t space[256];
            } buffer;
            real_WPADRead(chan, &buffer);
            if (buffer.status.core.extensionType == WPAD_EXT_BALANCE_BOARD) {
                memcpy(sample.raw, buffer.status.pressure, sizeof(sample.raw));
                sample.temperature = buffer.status.temperature;
                sample.battery = buffer.status.battery;
                rawUsable = boardScale.Convert(sample.raw, rawKg);
                if (rawUsable) wbcResult = WBCRead(&buffer.status, wbcKg, BOARD_SENSORS);
            }
        }

        const float seconds = std::clamp((float) OSTicksToMilliseconds(now - boardUpdateTime) / 1000.0f, 0.0f, 0.1f);
        if (wbcResult >= 0 && UsableWeights(wbcKg)) {
            memcpy(kg, wbcKg, sizeof(kg));
            sample.source = 'W';
            const bool wasKnown = boardOffsets.known;
            boardOffsets.Learn(kg, wbcResult == 0, seconds);
            if (boardOffsets.known) boardOffsets.Subtract(kg);
            else                    memset(kg, 0, sizeof(kg));     // can't tell the player's weight yet
            if (boardOffsets.known && !wasKnown) LogBoard("measured the empty board", 1);
        } else if (rawUsable) {
            memcpy(kg, rawKg, sizeof(kg));
            sample.source = 'R';
        }

        // If the board stays silent, help it once
        if (sample.source == '-' && OSTicksToMilliseconds(now - boardFoundTime) > 3000) {
            if (format != WPAD_FMT_BALANCE_BOARD && !boardFormatSet) {
                boardFormatSet = true;
                LogBoard("set the data format, result", real_WPADSetDataFormat(chan, WPAD_FMT_BALANCE_BOARD));
            } else if (!boardWoken && OSTicksToMilliseconds(now - boardFoundTime) > 5000) {
                boardWoken = true;
                LogBoard("sent the switch-on command, result", WPADControlBLC(chan, WPAD_BALANCE_BOARD_CMD_ON, BoardCommandDone));
            }
        }

        if (seconds > 0.0f) {
            BoardUpdate(kg, seconds);
            boardUpdateTime = now;
        }

        if (OSTicksToMilliseconds(now - boardSampleTime) >= 200) {
            boardSampleTime = now;
            const BoardMotion m = BoardGet();
            for (int i = 0; i < BOARD_SENSORS; ++i) sample.kg[i] = (float) kg[i];
            sample.leanX = m.leanX;
            sample.leanY = m.leanY;
            sample.pitch = m.angle.x;
            sample.yaw   = m.angle.y;
            sample.wbcResult = (int16_t) wbcResult;
            boardSamples[boardSampleCount++ % std::size(boardSamples)] = sample;
        }
    }
    busy.clear();
}

static BoardVec ToBoardVec(const VPADVec3D &v) { return {v.x, v.y, v.z}; }

// Replaces the GamePad's motion data while someone stands on the board
static void ApplyBoard(VPADStatus *buffers, int n) {
    if (!source.hasMotion) {
        const OSTime now = OSGetSystemTime();
        const VPADStatus &v = buffers[0];
        gyroCheck.Add(ToBoardVec(v.gyro), ToBoardVec(v.angle), ToBoardVec(v.direction.x), ToBoardVec(v.direction.y),
                      ToBoardVec(v.direction.z), (float) OSTicksToMicroseconds(now - boardRealPadTime) / 1000000.0f);
        boardRealPad = v;
        boardRealPadTime = now;
    }

    const BoardMotion m = BoardGet();
    if (boardChan < 0 || !m.active) return;

    // Count each axis the way the real GamePad does, as far as that is known
    auto sign = [](int axis) { return gyroCheck.GyroFactor(axis) < 0.0f ? -1.0f : 1.0f; };
    auto angleSign = [&](int axis) { return gyroCheck.AngleFactor(axis) < 0.0f ? -sign(axis) : sign(axis); };
    for (int i = 0; i < n; ++i) {
        VPADStatus &v = buffers[i];
        auto &motion = GamepadMotion(v);
        motion.acc = {m.acc.x, m.acc.y, m.acc.z};
        motion.magnitude = 1.0f;
        motion.variation = 0.0f;
        v.gyro  = {m.gyro.x * sign(0), m.gyro.y * sign(1), m.gyro.z * sign(2)};
        v.angle = {m.angle.x * angleSign(0), m.angle.y * angleSign(1), m.angle.z * angleSign(2)};
        v.direction.x = {m.axisX.x, m.axisX.y, m.axisX.z};
        v.direction.y = {m.axisY.x, m.axisY.y, m.axisY.z};
        v.direction.z = {m.axisZ.x, m.axisZ.y, m.axisZ.z};
    }
}

static std::string BoardStatus() {
    if (!pluginEnabled)      return "Board: plugin is off";
    if (!IsGame(titleId))    return "Board: start a game first";
    if (GamepadConverted())  return "Board: GamePad is set to another controller";
    if (!kpadReady)          return "Board: waiting for the game";
    if (boardChan < 0)       return "Board: not connected, press its power button";
    if (boardSampleCount == 0 || boardSamples[(boardSampleCount - 1) % std::size(boardSamples)].source == '-') return "Board: connected, no weight data";
    if (!boardOffsets.known && boardSamples[(boardSampleCount - 1) % std::size(boardSamples)].source == 'W') return "Board: step off for a second, to measure it empty";
    return BoardGet().active ? "Board: works" : "Board: connected, stand on it";
}

static void SaveBoardLog() {
    mkdir(PLUGIN_FOLDER, 0777);
    FILE *file = fopen(BOARD_LOG_FILE, "w");
    if (!file) return;
    auto seconds = [](OSTime time) { return (double) OSTicksToMilliseconds(time - gameStartTime) / 1000.0; };

    fprintf(file, "Balance Board log, game %08X\n%s\nflip: %d, strength: %d%%, style: %d\n", (unsigned) titleId, BoardStatus().c_str(), boardFlip, boardStrength, boardStyle);
    fprintf(file, "empty board: %.2f %.2f %.2f %.2f (known: %d)\n", boardOffsets.offset[0], boardOffsets.offset[1],
            boardOffsets.offset[2], boardOffsets.offset[3], boardOffsets.known);
    if (kpadReady) fprintf(file, "boards allowed: %d\n", (int) WPADIsEnabledWBC());

    const VPADStatus &v = boardRealPad;
    const auto &motion = GamepadMotion(v);
    fprintf(file, "\nReal GamePad\n");
    fprintf(file, "gyro factor %.2f %.2f %.2f, angle factor %.2f %.2f %.2f (0 = not moved enough)\n",
            gyroCheck.GyroFactor(0), gyroCheck.GyroFactor(1), gyroCheck.GyroFactor(2),
            gyroCheck.AngleFactor(0), gyroCheck.AngleFactor(1), gyroCheck.AngleFactor(2));
    fprintf(file, "acc %.2f %.2f %.2f, gyro %.3f %.3f %.3f, angle %.3f %.3f %.3f\n", motion.acc.x, motion.acc.y, motion.acc.z,
            v.gyro.x, v.gyro.y, v.gyro.z, v.angle.x, v.angle.y, v.angle.z);
    fprintf(file, "direction x %.2f %.2f %.2f, y %.2f %.2f %.2f, z %.2f %.2f %.2f\n",
            v.direction.x.x, v.direction.x.y, v.direction.x.z, v.direction.y.x, v.direction.y.y, v.direction.y.z,
            v.direction.z.x, v.direction.z.y, v.direction.z.z);

    fprintf(file, "\nEvents\n");
    for (uint32_t i = 0; i < std::min<uint32_t>(boardEventCount, std::size(boardEvents)); ++i) {
        fprintf(file, "%.3f s  %s: %d\n", seconds(boardEvents[i].time), boardEvents[i].what, boardEvents[i].value);
    }

    fprintf(file, "\nWeight in kg (without the empty board) and raw values: top right, bottom right, top left, bottom left\n");
    const uint32_t kept = std::min<uint32_t>(boardSampleCount, std::size(boardSamples));
    for (uint32_t i = boardSampleCount - kept; i < boardSampleCount; ++i) {
        const BoardSample &b = boardSamples[i % std::size(boardSamples)];
        fprintf(file, "%.1f s  %c %.1f %.1f %.1f %.1f  raw %u %u %u %u  lean %.2f %.2f  pitch %.3f yaw %.3f  wbc %d temp %d bat %u\n",
                seconds(b.time), b.source, b.kg[0], b.kg[1], b.kg[2], b.kg[3], b.raw[0], b.raw[1], b.raw[2], b.raw[3],
                b.leanX, b.leanY, b.pitch, b.yaw, b.wbcResult, b.temperature, b.battery);
    }
    fclose(file);
}

// ---- Config menu ----

static const WUPSConfigItemMultipleValues::ValuePair kModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_SIDEWAYS, "Sideways Remote"},
    {MODE_PRO,      "Pro Controller"},
};

static const WUPSConfigItemMultipleValues::ValuePair kGcModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_SIDEWAYS, "Sideways Remote"},
    {MODE_PRO,      "Pro Controller"},
};

static const WUPSConfigItemMultipleValues::ValuePair kNunchukModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_SIDEWAYS, "Sideways Remote"},
    {MODE_PRO,      "Pro Controller"},
    {MODE_GAMEPAD,  "GamePad (experimental)"},
};

static const WUPSConfigItemMultipleValues::ValuePair kProModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_GAMEPAD,  "GamePad (experimental)"},
};

static const WUPSConfigItemMultipleValues::ValuePair kGamepadModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_SIDEWAYS, "Sideways Remote"},
    {MODE_PRO,      "Pro Controller"},
    {MODE_CLASSIC,  "Classic Controller"},
};

static const WUPSConfigItemMultipleValues::ValuePair kBoardModeValues[] = {
    {BOARD_OFF,  "None"},
    {BOARD_GYRO, "Gyro (experimental)"},
};

static const WUPSConfigItemMultipleValues::ValuePair kBoardFlipValues[] = {
    {0, "Normal"},
    {1, "Flip left/right"},
    {2, "Flip up/down"},
    {3, "Flip both"},
};

static const WUPSConfigItemMultipleValues::ValuePair kBoardStyleValues[] = {
    {0, "Lean more = faster"},
    {1, "Smooth"},
};

static const WUPSConfigItemMultipleValues::ValuePair kBoardStrengthValues[] = {
    {50,  "Weak"},
    {100, "Normal"},
    {160, "Strong"},
};

template<size_t N>
static void FixMode(int &mode, const WUPSConfigItemMultipleValues::ValuePair (&values)[N], int fallback) {
    for (const auto &value : values) {
        if ((int) value.value == mode) return;
    }
    mode = fallback;
}

// Layout choices shown in the menu. Entry 0 is the built-in layout, the rest are file names.
static std::vector<std::string> layoutChoices;

static void FindLayouts() {
    layoutChoices.clear();
    if (DIR *dir = opendir(LAYOUT_FOLDER)) {
        while (const dirent *entry = readdir(dir)) {
            const std::string name = entry->d_name;
            // Names starting with "." are hidden files (macOS makes "._Name.ini" copies)
            if (name.size() > 4 && name[0] != '.' && strcasecmp(name.c_str() + name.size() - 4, ".ini") == 0) {
                layoutChoices.push_back(name);
            }
        }
        closedir(dir);
    }
    // Keep the saved choice in the list even if its file is gone
    if (!layoutFile.empty() && std::find(layoutChoices.begin(), layoutChoices.end(), layoutFile) == layoutChoices.end()) {
        layoutChoices.push_back(layoutFile);
    }
    std::sort(layoutChoices.begin(), layoutChoices.end());
    layoutChoices.insert(layoutChoices.begin(), "");
}

// Forget faked formats, the game will set its format again for the new mode
static void ForgetForcedFormats() {
    memset(formatForced, 0, sizeof(formatForced));
    gamepadFormat = WPAD_FMT_CORE;
    memset(gcFormat, 0, sizeof(gcFormat));
}

void boolItemChanged(ConfigItemBoolean *item, bool newValue) {
    if (std::string_view(ENABLE_CONFIG_ID) == item->identifier) {
        pluginEnabled = newValue;
        ForgetForcedFormats();
        WUPSStorageAPI::Store(item->identifier, newValue);
    }
}

void layoutItemChanged(ConfigItemMultipleValues *item, uint32_t newValue) {
    if (newValue >= layoutChoices.size()) return;
    layoutFile = layoutChoices[newValue];   // loaded when the menu closes
    WUPSStorageAPI::Store(item->identifier, layoutFile);
}

void modeItemChanged(ConfigItemMultipleValues *item, uint32_t newValue) {
    ForgetForcedFormats();
    if (std::string_view(CCMODE_CONFIG_ID) == item->identifier) {
        ccMode = (int) newValue;
        WUPSStorageAPI::Store(item->identifier, ccMode);
    }
    if (std::string_view(NCMODE_CONFIG_ID) == item->identifier) {
        ncMode = (int) newValue;
        WUPSStorageAPI::Store(item->identifier, ncMode);
    }
    if (std::string_view(PROMODE_CONFIG_ID) == item->identifier) {
        proMode = (int) newValue;
        WUPSStorageAPI::Store(item->identifier, proMode);
    }
    if (std::string_view(GPMODE_CONFIG_ID) == item->identifier) {
        gpMode = (int) newValue;
        prevGamepadHold = 0;
        WUPSStorageAPI::Store(item->identifier, gpMode);
    }
}

void gcModeItemChanged(ConfigItemMultipleValues *item, uint32_t newValue) {
    ForgetForcedFormats();
    gcMode = (int) newValue;    // the adapter is started or stopped when the menu closes
    WUPSStorageAPI::Store(item->identifier, gcMode);
}

void boardItemChanged(ConfigItemMultipleValues *item, uint32_t newValue) {
    const std::string_view id = item->identifier;
    if (id == BOARD_CONFIG_ID)         boardMode = (int) newValue;
    if (id == BOARDFLIP_CONFIG_ID)     boardFlip = (int) newValue;
    if (id == BOARDSTYLE_CONFIG_ID)    boardStyle = (int) newValue;
    if (id == BOARDSTRENGTH_CONFIG_ID) boardStrength = (int) newValue;
    WUPSStorageAPI::Store(item->identifier, (int) newValue);
}

void slotItemChanged(ConfigItemIntegerRange *item, int newValue) {
    ForgetForcedFormats();
    gpSlot = newValue;
    WUPSStorageAPI::Store(item->identifier, gpSlot);
}

WUPSConfigAPICallbackStatus ConfigMenuOpenedCallback(WUPSConfigCategoryHandle rootHandle) {
    configMenuOpen = true;
    GcRumbleOff();      // the game can't turn it off while the menu is open
    WUPSConfigCategory root = WUPSConfigCategory(rootHandle);

    // If one item can't be created, show why and keep the rest of the menu usable
    auto add = [&root](const char *name, auto create) {
        try {
            root.add(create());
        } catch (std::exception &e) {
            try {
                root.add(WUPSConfigItemStub::Create(std::string(name) + ": " + e.what()));
            } catch (std::exception &) {
            }
        }
    };

    try {
        // At the top, so that it can't be overlooked
        if (IsGame(titleId)) {
            mkdir(PLUGIN_FOLDER, 0777);
            CtlSave(CTL_LOG_FILE, "plugin on: " + std::to_string(pluginEnabled) + ", modes: classic " + std::to_string(ccMode)
                    + ", nunchuk " + std::to_string(ncMode) + ", pro " + std::to_string(proMode) + ", gamepad " + std::to_string(gpMode)
                    + ", gamecube " + std::to_string(gcMode) + ", board " + std::to_string(boardMode) + "\ncontroller library: " + LibraryRange()
                    + "\nbutton mode: " + (!kpadReady ? "unknown" : LooseButtons(0) ? "loose" : "tight"));
        }
        if (gcMode != MODE_OFF) {
            if (!IsGame(titleId)) {
                add("Status", [&] { return WUPSConfigItemStub::Create("GC adapter: start a game first"); });
            } else {
                const std::string problem = GcProblem();
                if (!UsesGcAdapter(titleId)) add("Status", [&] { return WUPSConfigItemStub::Create(GcStatus()); });
                if (!problem.empty()) add("Status", [&] { return WUPSConfigItemStub::Create(problem); });
                SaveGcLog();
            }
        }
        if (boardMode != BOARD_OFF) {
            add("Status", [&] { return WUPSConfigItemStub::Create(BoardStatus()); });
            if (IsGame(titleId)) SaveBoardLog();
        }
        if (proMode == MODE_GAMEPAD || ncMode == MODE_GAMEPAD) {
            add("Status", [&] { return WUPSConfigItemStub::Create(SourceStatus()); });
            SaveGyroLog();
        }

        add("WiiUInputPlugin", [&] { return WUPSConfigItemBoolean::Create(ENABLE_CONFIG_ID, "WiiUInputPlugin",
                                               true, pluginEnabled,
                                               &boolItemChanged); });

        add("Classic Controller", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                CCMODE_CONFIG_ID, "Classic Controller as",
                (int32_t) MODE_SIDEWAYS, (int32_t) ccMode,
                kModeValues, &modeItemChanged); });

        add("Nunchuk", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                NCMODE_CONFIG_ID, "Wii Remote + Nunchuk as",
                (int32_t) MODE_SIDEWAYS, (int32_t) ncMode,
                kNunchukModeValues, &modeItemChanged); });

        add("Pro Controller", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                PROMODE_CONFIG_ID, "Pro Controller as",
                (int32_t) MODE_OFF, (int32_t) proMode,
                kProModeValues, &modeItemChanged); });

        add("GamePad", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                GPMODE_CONFIG_ID, "GamePad as",
                (int32_t) MODE_OFF, (int32_t) gpMode,
                kGamepadModeValues, &modeItemChanged); });

        add("Slot", [&] { return WUPSConfigItemIntegerRange::Create(
                GPSLOT_CONFIG_ID, "GamePad controller slot",
                1, gpSlot, 1, 7, &slotItemChanged); });

        add("GameCube", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                GCMODE_CONFIG_ID, "GameCube controllers as",
                (int32_t) MODE_OFF, (int32_t) gcMode,
                kGcModeValues, &gcModeItemChanged); });

        add("Balance Board", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                BOARD_CONFIG_ID, "Balance Board",
                (int32_t) BOARD_OFF, (int32_t) boardMode,
                kBoardModeValues, &boardItemChanged); });

        add("Board style", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                BOARDSTYLE_CONFIG_ID, "Balance Board style",
                0, (int32_t) boardStyle,
                kBoardStyleValues, &boardItemChanged); });

        add("Board strength", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                BOARDSTRENGTH_CONFIG_ID, "Balance Board strength",
                100, (int32_t) boardStrength,
                kBoardStrengthValues, &boardItemChanged); });

        add("Board direction", [&] { return WUPSConfigItemMultipleValues::CreateFromValue(
                BOARDFLIP_CONFIG_ID, "Balance Board direction",
                0, (int32_t) boardFlip,
                kBoardFlipValues, &boardItemChanged); });

        FindLayouts();
        std::vector<WUPSConfigItemMultipleValues::ValuePair> layoutValues;
        int current = 0;
        for (size_t i = 0; i < layoutChoices.size(); ++i) {
            std::string_view name = "Built-in";
            if (i > 0) {
                name = layoutChoices[i];
                name.remove_suffix(4);      // ".ini"
            }
            layoutValues.push_back({(uint32_t) i, name});
            if (layoutChoices[i] == layoutFile) current = (int) i;
        }
        add("Layout", [&] { return WUPSConfigItemMultipleValues::CreateFromIndex(
                LAYOUT_CONFIG_ID, "Button layout", 0, current,
                layoutValues, &layoutItemChanged); });

        if (layoutResult == LAYOUT_NOT_FOUND) {
            add("Status", [&] { return WUPSConfigItemStub::Create("Layout file not found, using Built-in"); });
        } else if (layoutResult > 0) {
            add("Status", [&] { return WUPSConfigItemStub::Create("Layout lines skipped (mistakes): " + std::to_string(layoutResult)); });
        }
    } catch (std::exception &e) {
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }

    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

static void ApplyBoardSettings() {
    BoardSetFlip(boardFlip & 1, boardFlip & 2);
    BoardSetStrength((float) boardStrength / 100.0f);
    BoardSetSmooth(boardStyle == 1);
}

static const char *const kBoardEmptyIds[BOARD_SENSORS] = {"boardempty0", "boardempty1", "boardempty2", "boardempty3"};

// Remembers the empty board, so that it also works when someone already stands on it
static void StoreEmptyBoard() {
    if (!boardOffsets.known) return;
    for (int i = 0; i < BOARD_SENSORS; ++i) {
        const int value = (int) std::lround(boardOffsets.offset[i] * 100.0);
        if (value != boardEmpty[i]) WUPSStorageAPI::Store(kBoardEmptyIds[i], value);
        boardEmpty[i] = value;
    }
}

void ConfigMenuClosedCallback() {
    StoreEmptyBoard();
    WUPSStorageAPI::SaveStorage();
    LoadLayout();   // also picks up edits to the file

    // The controllers or their modes may have changed, so look for the GamePad replacement again
    if (gyroChan >= 0 && (ncMode != MODE_GAMEPAD || !pluginEnabled)) {
        real_KPADDisableMpls((KPADChan) gyroChan);
        gyroChan = -1;
    }
    sourceChan = -1;
    gyroAttempts = 0;
    gyroPlugIns = 0;
    resyncMergedHold = true;
    configMenuOpen = false;
    UpdateGcAdapter();
    UpdateRemotes();
    ForgetBoard();
    ApplyBoardSettings();
}

INITIALIZE_PLUGIN() {
    WUPSConfigAPIOptionsV1 configOptions = {.name = "WiiUInputPlugin"};
    WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);

    WUPSStorageAPI::GetOrStoreDefault(ENABLE_CONFIG_ID, pluginEnabled, true);
    WUPSStorageAPI::GetOrStoreDefault(CCMODE_CONFIG_ID, ccMode, (int) MODE_SIDEWAYS);
    WUPSStorageAPI::GetOrStoreDefault(NCMODE_CONFIG_ID, ncMode, (int) MODE_SIDEWAYS);
    WUPSStorageAPI::GetOrStoreDefault(PROMODE_CONFIG_ID, proMode, (int) MODE_OFF);
    WUPSStorageAPI::GetOrStoreDefault(GPMODE_CONFIG_ID, gpMode, (int) MODE_OFF);
    WUPSStorageAPI::GetOrStoreDefault(GCMODE_CONFIG_ID, gcMode, (int) MODE_OFF);
    WUPSStorageAPI::GetOrStoreDefault(BOARD_CONFIG_ID, boardMode, (int) BOARD_OFF);
    WUPSStorageAPI::GetOrStoreDefault(BOARDFLIP_CONFIG_ID, boardFlip, 0);
    WUPSStorageAPI::GetOrStoreDefault(GPSLOT_CONFIG_ID, gpSlot, 1);
    gpSlot = std::clamp(gpSlot, 1, 7);

    // Another version of the plugin may have saved a mode that this one doesn't have
    FixMode(ccMode,  kModeValues,        MODE_SIDEWAYS);
    FixMode(ncMode,  kNunchukModeValues, MODE_SIDEWAYS);
    FixMode(proMode, kProModeValues,     MODE_OFF);
    FixMode(gpMode,  kGamepadModeValues, MODE_OFF);
    FixMode(gcMode,  kGcModeValues,      MODE_OFF);
    FixMode(boardMode, kBoardModeValues, BOARD_OFF);
    FixMode(boardFlip, kBoardFlipValues, 0);
    WUPSStorageAPI::GetOrStoreDefault(BOARDSTRENGTH_CONFIG_ID, boardStrength, 100);
    FixMode(boardStrength, kBoardStrengthValues, 100);
    WUPSStorageAPI::GetOrStoreDefault(BOARDSTYLE_CONFIG_ID, boardStyle, 0);
    FixMode(boardStyle, kBoardStyleValues, 0);
    for (int i = 0; i < BOARD_SENSORS; ++i) {
        WUPSStorageAPI::GetOrStoreDefault(kBoardEmptyIds[i], boardEmpty[i], 0);
        boardOffsets.offset[i] = boardEmpty[i] / 100.0;
        boardOffsets.known |= boardEmpty[i] != 0;
    }
    ApplyBoardSettings();
    WUPSStorageAPI::GetOrStoreDefault(LAYOUT_CONFIG_ID, layoutFile, std::string());
    WUPSStorageAPI::SaveStorage();

    LayoutReset();
}

// The plugin stays loaded between games, so start each one clean
ON_APPLICATION_START() {
    configMenuOpen = false;
    memset(prevHold, 0, sizeof(prevHold));
    memset(prevProHold, 0, sizeof(prevProHold));
    prevGamepadHold = 0;
    memset(&lastGamepad, 0, sizeof(lastGamepad));
    titleId = OSGetTitleID();
    CtlReset(IsGame(titleId) ? titleId : 0);
    remotesOff = remotesKeptOn = false;
    LibraryForget();
    ForgetBoard();
    for (int &probe : boardLastProbe) probe = -999;
    boardEventCount = 0;
    boardSampleCount = 0;
    boardUpdateTime = boardSampleTime = boardRealPadTime = 0;
    gyroCheck = {};

    source = {};
    sourceChan = -1;
    resyncMergedHold = true;
    kpadReady = false;
    gameStartTime = OSGetSystemTime();
    gyroChan = -1;
    gyroAttempts = 0;
    gyroPlugIns = 0;
    gyroStarted = false;
    gyroLastExt = -1;
    gyroLogCount = 0;
    disableCalls = enableCalls = resetCalls = initCalls = 0;
    lastExt = lastFormat = lastMode = lastProbe = lastValid = -1;
    ForgetForcedFormats();
    LoadLayout();
    memset(prevGcHold, 0, sizeof(prevGcHold));
    memset(gcReportSeen, 0, sizeof(gcReportSeen));
    gcProbes = gcKpadReads = gcWpadReads = 0;
    GcReset();
    UpdateGcAdapter();
}

// Give the GamePad back while the game shuts down
ON_APPLICATION_REQUESTS_EXIT() {
    GcStop();
    CtlReset(0);
    titleId = 0;
    gyroChan = -1;      // from now on the game may turn MotionPlus off
}

// ---- Hooks ----

// The original function, needed by hooks that come before the VPADRead hook
extern int32_t (*real_VPADRead)(VPADChan, VPADStatus *, uint32_t, VPADReadError *) __attribute__((section(".data")));

static void FindLibrary() {
    OSDynLoad_Module module;
    if (OSDynLoad_Acquire("padscore.rpl", &module) != OS_DYNLOAD_OK) return;
    void *address = nullptr;
    if (OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, "KPADReadEx", &address) == OS_DYNLOAD_OK && address) {
        LibraryFind((uint32_t) (uintptr_t) address);
    }
    OSDynLoad_Release(module);
}

// Remember that the game has started the controller library (KPADInit goes through this too)
DECL_FUNCTION(void, KPADInitEx, KPADUnifiedWpadStatus *buffer, uint32_t count) {
    ++initCalls;
    CtlCall("KPADInitEx: count", (int) count, CTL_NONE, CTL_NONE, __builtin_return_address(0));
    FindLibrary();
    real_KPADInitEx(buffer, count);
    CtlLibraryStarted();
    kpadReady = true;
    AllowBoard();
}

DECL_FUNCTION(void, WPADEnableWiiRemote, BOOL enable) {
    remotesOff = !enable;
    remotesKeptOn = remotesOff && NeedsRemotes();
    CtlCall("WPADEnableWiiRemote: on, kept on by the plugin", enable, remotesKeptOn, CTL_NONE, __builtin_return_address(0));
    real_WPADEnableWiiRemote(enable || remotesKeptOn);
}

// The same games also disconnect a remote whenever it has no Nunchuk or Classic Controller plugged in
DECL_FUNCTION(void, WPADDisconnect, WPADChan chan) {
    WPADExtensionType ext = WPAD_EXT_DEV_NOT_FOUND;
    const int result = real_WPADProbe(chan, &ext);
    const bool isPro = result == 0 && ext == WPAD_EXT_PRO_CONTROLLER;
    const bool isBoard = IsBoardChan(chan) || (BoardEnabled() && result == 0 && ext == WPAD_EXT_BALANCE_BOARD);
    const bool ignore = isBoard || (remotesKeptOn && result != WPAD_ERROR_NO_CONTROLLER && !isPro);
    CtlCall(ignore ? "WPADDisconnect (ignored): channel, probe result, extension" : "WPADDisconnect: channel, probe result, extension",
            chan, result, result == 0 ? (int) ext : CTL_NONE, __builtin_return_address(0));
    if (!ignore) real_WPADDisconnect(chan);
}

// A game that doesn't use MotionPlus may keep turning it off, which would end the gyro of the
// GamePad replacement right after it started. The game doesn't see that controller anyway.
static bool KeepGyro(KPADChan chan) {
    return gyroChan >= 0 && chan == gyroChan;
}

DECL_FUNCTION(void, KPADDisableMpls, KPADChan chan) {
    if (disableCalls++ == 0) LogGyro("game turns MotionPlus off, channel", chan);
    if (!KeepGyro(chan)) real_KPADDisableMpls(chan);
}

DECL_FUNCTION(void, KPADEnableMpls, KPADChan chan, KPADMplsMode mode) {
    if (enableCalls++ == 0) LogGyro("game sets MotionPlus mode", mode);
    if (!KeepGyro(chan)) real_KPADEnableMpls(chan, mode);
}

// Only counted, for the log
DECL_FUNCTION(void, KPADReset) {
    if (resetCalls++ == 0) LogGyro("game resets the library", 0);
    real_KPADReset();
}

// Games use these to re-center the gyro
DECL_FUNCTION(void, VPADSetGyroAngle, VPADChan chan, float ax, float ay, float az) {
    real_VPADSetGyroAngle(chan, ax, ay, az);
    if (chan == VPAD_CHAN_0) BoardSetAngle(ax, ay);
    if (chan == VPAD_CHAN_0 && source.hasMotion && SourceWanted()) KPADSetMplsAngle((KPADChan) sourceChan, ax, ay, az);
}

DECL_FUNCTION(void, VPADSetGyroDirection, VPADChan chan, VPADDirection *dir) {
    real_VPADSetGyroDirection(chan, dir);
    if (chan == VPAD_CHAN_0 && dir) BoardSetAngle(0.0f, atan2f(dir->z.x, dir->z.z) / 6.2831853f);
    if (chan == VPAD_CHAN_0 && dir && source.hasMotion && SourceWanted()) {
        KPADBase3D base;
        static_assert(sizeof(base) == sizeof(*dir));
        memcpy(&base, dir, sizeof(base));
        KPADSetMplsDirection((KPADChan) sourceChan, &base);
    }
}

DECL_FUNCTION(void, VPADSetGyroDirectionMag, VPADChan chan, float mag) {
    real_VPADSetGyroDirectionMag(chan, mag);
    if (chan == VPAD_CHAN_0 && source.hasMotion && SourceWanted()) KPADSetMplsDirectionMag((KPADChan) sourceChan, mag);
}

// Pro mode: tell the game a Pro Controller is attached instead of the real extension
DECL_FUNCTION(WPADError, WPADProbe, WPADChan chan, WPADExtensionType *outExtensionType) {
    if (IsGamepadChan(chan)) {
        if (outExtensionType) *outExtensionType = GamepadExtension();
        return (WPADError) 0;
    }
    if (IsGcChan(chan)) {
        ++gcProbes;
        if (outExtensionType) *outExtensionType = ExtensionOf(gcMode);
        return (WPADError) 0;
    }

    if (IsBoardChan(chan) && !LibraryContains(__builtin_return_address(0))) return WPAD_ERROR_NO_CONTROLLER;

    WPADError res = real_WPADProbe(chan, outExtensionType);
    WPADDataFormat unused;
    if (res == 0 && outExtensionType && !LibraryContains(__builtin_return_address(0)) && ProSubstitute(*outExtensionType, unused)) {
        *outExtensionType = WPAD_EXT_PRO_CONTROLLER;
    }
    CtlCall("WPADProbe: channel, result, extension shown", chan, res,
            res == 0 && outExtensionType ? (int) *outExtensionType : CTL_NONE, __builtin_return_address(0));
    return res;
}

// Pro mode: the game asks for Pro format, but the hardware must keep sending the real format
DECL_FUNCTION(WPADError, WPADSetDataFormat, WPADChan chan, WPADDataFormat fmt) {
    CtlCall("WPADSetDataFormat: channel, format", chan, fmt, CTL_NONE, __builtin_return_address(0));
    if (IsGamepadChan(chan)) {
        gamepadFormat = fmt;
        return (WPADError) 0;
    }
    if (IsGcChan(chan)) {
        gcFormat[chan] = fmt;
        return (WPADError) 0;
    }

    // The library picks the right format for the real controller by itself
    if (chan >= 0 && chan <= 6 && !LibraryContains(__builtin_return_address(0))) {
        if (fmt == WPAD_FMT_PRO_CONTROLLER) {
            WPADExtensionType ext;
            WPADDataFormat realFmt;
            if (real_WPADProbe(chan, &ext) == 0 && ProSubstitute(ext, realFmt)) {
                gameFormat[chan] = fmt;
                formatForced[chan] = true;
                // Keep a format that already fits: the ones with motion data and pointer follow directly after
                // the basic one. Otherwise the game and the library would keep changing it back and forth.
                const WPADDataFormat current = real_WPADGetDataFormat(chan);
                if (LibraryFound() && current >= realFmt && current <= realFmt + 2) return (WPADError) 0;
                return real_WPADSetDataFormat(chan, realFmt);
            }
        }
        formatForced[chan] = false;
    }
    return real_WPADSetDataFormat(chan, fmt);
}

DECL_FUNCTION(WPADDataFormat, WPADGetDataFormat, WPADChan chan) {
    if (IsGamepadChan(chan)) return GamepadFormat();
    if (IsGcChan(chan)) return FormatOf(gcMode, gcFormat[chan]);
    if (ShouldConvert() && chan >= 0 && chan <= 6 && formatForced[chan] && !LibraryContains(__builtin_return_address(0))) {
        return gameFormat[chan];
    }
    return real_WPADGetDataFormat(chan);
}

// KPADReadEx for the slot the GamePad has taken over
static int32_t ReadGamepad(int chan, KPADStatus *data, uint32_t size, KPADError *err) {
    static VPADStatus samples[16];      // too big for some games' stacks
    static std::mutex samplesMutex;

    KPADError unused;
    if (!err) err = &unused;
    if (!data || size == 0) {
        *err = KPAD_ERROR_NO_SAMPLES;
        return 0;
    }

    auto lock = std::scoped_lock(samplesMutex);
    VPADReadError vpadError = VPAD_READ_SUCCESS;
    const int32_t n = real_VPADRead(VPAD_CHAN_0, samples, std::min<uint32_t>(size, std::size(samples)), &vpadError);
    if (n <= 0 || vpadError != VPAD_READ_SUCCESS) {
        *err = vpadError == VPAD_READ_INVALID_CONTROLLER ? KPAD_ERROR_INVALID_CONTROLLER
             : vpadError == VPAD_READ_BUSY               ? KPAD_ERROR_BUSY
                                                         : KPAD_ERROR_NO_SAMPLES;
        return 0;
    }

    Presses presses(LooseButtons(chan), GamepadHold(samples[0]), prevGamepadHold);
    for (int i = n - 1; i >= 0; --i) {          // oldest to newest
        uint32_t hold = GamepadHold(samples[i]);
        const uint32_t prev = presses.Next(hold);
        WriteGamepadSample(data[i], samples[i], hold, prev);
    }
    lastGamepad = samples[0];
    *err = KPAD_ERROR_OK;
    return n;
}

DECL_FUNCTION(int32_t, KPADReadEx, KPADChan chan, KPADStatus *data, uint32_t size, KPADError *err) {
    if (IsGamepadChan(chan)) return ReadGamepad(chan, data, size, err);
    if (IsGcChan(chan)) {
        ++gcKpadReads;
        return ReadGc(chan, data, size, err);
    }

    // This controller acts as the GamePad. Only hidden here: the controller library itself uses
    // WPADProbe and WPADRead, so faking those could cut off this plugin's own input.
    if (IsSourceChan(chan)) {
        if (err) *err = KPAD_ERROR_NO_SAMPLES;
        return 0;
    }

    if (IsBoardChan(chan)) {
        if (err) *err = KPAD_ERROR_INVALID_CONTROLLER;
        return 0;
    }

    KPADError ownError = KPAD_ERROR_OK;
    if (!err) err = &ownError;
    int32_t n = real_KPADReadEx(chan, data, size, err);
    CtlCall("KPADRead: channel, error, real extension", chan, *err, n > 0 && data ? (int) data[0].extensionType : CTL_NONE);
    if (n <= 0 || chan < 0 || chan > 6) return n;

    // Buttons are tracked even while real input is passed through, so that a button
    // held while the config menu closes is not seen as a new press
    const bool convert = ShouldConvert();
    auto modeOf = [](const KPADStatus &k) -> int {
        const int mode = IsClassic(k.extensionType) ? ccMode : IsNunchuk(k.extensionType) ? ncMode : MODE_OFF;
        // WPADProbe does not fake a Pro Controller while MotionPlus is on, so don't do it here either
        if (mode == MODE_PRO && k.extensionType != WPAD_EXT_CLASSIC && k.extensionType != WPAD_EXT_NUNCHUK) return MODE_OFF;
        return mode;
    };
    auto pro = [](const KPADStatus &k) { return IsClassic(k.extensionType) ? ProFromClassic(k) : ProFromNunchuk(k); };
    auto sideways = [](const KPADStatus &k) { return IsClassic(k.extensionType) ? SidewaysFromClassic(k) : SidewaysFromNunchuk(k); };

    const int newestMode = modeOf(data[0]);
    if (newestMode != MODE_SIDEWAYS) prevHold[chan] = 0;
    if (newestMode != MODE_PRO)      prevProHold[chan] = 0;
    const bool loose = LooseButtons(chan);
    Presses proPresses(loose, newestMode == MODE_PRO ? pro(data[0]).hold : 0, prevProHold[chan]);
    Presses sidewaysPresses(loose, newestMode == MODE_SIDEWAYS ? sideways(data[0]) : 0, prevHold[chan]);

    for (int i = n - 1; i >= 0; --i) {          // oldest to newest
        KPADStatus &k = data[i];
        const int mode = modeOf(k);
        if (mode == MODE_PRO) {
            ProInput in = pro(k);
            const uint32_t prev = proPresses.Next(in.hold);
            if (convert) WriteProSample(k, in, prev);
        } else if (mode == MODE_SIDEWAYS) {
            uint32_t hold = sideways(k);
            const uint32_t prev = sidewaysPresses.Next(hold);
            if (convert) WriteSidewaysSample(k, hold, prev);
        }
    }
    return n;
}

static void StartLibrary() {
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    if (kpadReady || !MsPassedSince(gameStartTime, KPAD_WAIT_MS) || busy.test_and_set()) return;
    if (!kpadReady) {
        KPADInit();
        kpadReady = true;
    }
    busy.clear();
}

// Finds the controller that acts as the GamePad and reads its newest state into "source".
// Leaves sourceChan at -1 if there is none.
static void UpdateSource() {
    // The game may read the GamePad from several threads. Whoever comes second uses the last state.
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    if (busy.test_and_set()) return;

    StartLibrary();
    if (kpadReady) {
        if (proMode == MODE_GAMEPAD && !WPADIsEnabledURC()) WPADEnableURCC(TRUE);

        // Keep the current controller while it is connected, otherwise take the first one that fits
        auto fits = [](int chan) {
            WPADExtensionType ext;
            return !IsGamepadChan(chan) && real_WPADProbe((WPADChan) chan, &ext) == 0 && IsSourceExtension(ext);
        };
        // "Not ready" just means that the library is busy with it for a moment
        auto busyNow = [](int chan) {
            WPADExtensionType ext;
            return real_WPADProbe((WPADChan) chan, &ext) == WPAD_ERROR_NOT_READY;
        };
        if (sourceChan < 0 || (!fits(sourceChan) && !busyNow(sourceChan) && !GyroStarting(sourceChan))) {
            source = {};
            sourceChan = -1;
            gyroLastExt = -1;
            for (int chan = 0; chan <= 6 && sourceChan < 0; ++chan) {
                if (fits(chan)) sourceChan = chan;
            }
        }

        if (sourceChan >= 0) {
            if (gyroChan >= 0) {
                WPADExtensionType probed = WPAD_EXT_DEV_NOT_FOUND;
                const int result = real_WPADProbe((WPADChan) sourceChan, &probed);
                LogGyroChange("probe", result == 0 ? (int) probed : result, lastProbe);
                LogGyroChange("mode", KPADGetMplsStatus((KPADChan) sourceChan), lastMode);
            }

            static KPADStatus samples[16];      // too big for some games' stacks
            KPADError err = KPAD_ERROR_OK;
            const int32_t n = real_KPADReadEx((KPADChan) sourceChan, samples, std::size(samples), &err);
            // No new sample just means that nothing changed
            if (n > 0) {
                const uint8_t ext = samples[0].extensionType;
                if (ncMode == MODE_GAMEPAD) {
                    LogGyroChange("extension", ext, lastExt);
                    LogGyroChange("format", samples[0].format, lastFormat);
                }

                const bool isRemote = IsNunchuk(ext) || (ext == WPAD_EXT_MPLUS && sourceChan == gyroChan);
                if (isRemote || IsSourceExtension(ext)) source = SourceFromSample(samples[0]);
                LogGyroChange("gyro data", source.hasMotion, lastValid);
                if (source.hasMotion) {
                    if (ext == WPAD_EXT_MPLUS && !GyroStarting(sourceChan)) {
                        // The Nunchuk did not follow. Its stick matters more than the gyro.
                        LogGyro("gave up on gyro", 0);
                        real_KPADDisableMpls((KPADChan) sourceChan);
                        gyroChan = -1;
                        gyroAttempts = GYRO_MAX_ATTEMPTS;
                        source.hasMotion = false;
                    } else if (IsNunchuk(ext)) {
                        gyroAttempts = 1;   // allows new attempts if it stops working later
                        gyroPlugIns = 0;
                    }
                } else if (isRemote) {
                    NoticeNunchuk(ext);
                    EnableGyro(sourceChan);
                } else {
                    gyroLastExt = ext;
                }
            }
        }
    }
    busy.clear();
}

// Adds the controller's input to GamePad samples. The real GamePad keeps working, including its touch screen.
static void MergeSource(VPADStatus *buffers, int n) {
    const SourceState s = source;

    // In "loose" mode (the default) games expect every sample to have the same buttons
    const bool loose = VPADGetButtonProcMode(VPAD_CHAN_0) == VPAD_BUTTON_PROC_MODE_LOOSE;
    const uint32_t newestHold = buffers[0].hold;
    const uint32_t before = prevMergedHold;

    for (int i = n - 1; i >= 0; --i) {          // oldest to newest
        VPADStatus &v = buffers[i];
        const uint32_t hold = (loose ? newestHold : v.hold) | s.hold;
        uint32_t prev = loose ? before : prevMergedHold;
        if (resyncMergedHold) prev = hold;

        const uint32_t repeat = v.trigger & VPAD_BUTTON_REPEAT;
        v.hold    = hold;
        v.trigger = (hold & ~prev & ~VPAD_BUTTON_REPEAT) | repeat;
        v.release = ~hold & prev & ~VPAD_BUTTON_REPEAT;
        prevMergedHold = hold;

        // Whichever stick is pushed further wins
        if (s.lx * s.lx + s.ly * s.ly > v.leftStick.x * v.leftStick.x + v.leftStick.y * v.leftStick.y) {
            v.leftStick = {s.lx, s.ly};
        }
        if (s.rx * s.rx + s.ry * s.ry > v.rightStick.x * v.rightStick.x + v.rightStick.y * v.rightStick.y) {
            v.rightStick = {s.rx, s.ry};
        }

        if (s.hasMotion) {
            auto &motion = GamepadMotion(v);
            motion.acc = {s.acc.x, s.acc.y, s.acc.z};
            motion.magnitude = s.accMagnitude;
            motion.variation = s.accVariation;
            v.gyro  = {s.gyro.vel.x, s.gyro.vel.y, s.gyro.vel.z};
            v.angle = {s.gyro.angles.x, s.gyro.angles.y, s.gyro.angles.z};
            v.direction.x = {s.gyro.dir.x.x, s.gyro.dir.x.y, s.gyro.dir.x.z};
            v.direction.y = {s.gyro.dir.y.x, s.gyro.dir.y.y, s.gyro.dir.y.z};
            v.direction.z = {s.gyro.dir.z.x, s.gyro.dir.z.y, s.gyro.dir.z.z};
        }
    }
    resyncMergedHold = false;
}

// A GamePad lying still on a table, for when the real one can't be read
static void WriteIdleGamepad(VPADStatus &v) {
    memset(&v, 0, sizeof(v));
    auto &motion = GamepadMotion(v);
    motion.acc.y = -1.0f;
    motion.magnitude = 1.0f;
    motion.vertical.x = 1.0f;
    v.direction.x.x = 1.0f;
    v.direction.y.y = 1.0f;
    v.direction.z.z = 1.0f;
    v.battery = 0xC0;
}

// While the GamePad acts as another controller, the game must not see it as a GamePad too
DECL_FUNCTION(int32_t, VPADRead, VPADChan chan, VPADStatus *buffers, uint32_t count, VPADReadError *outError) {
    if (chan == VPAD_CHAN_0) CtlWatch();
    const bool useBoard = chan == VPAD_CHAN_0 && buffers && count > 0 && BoardWanted();
    if (useBoard) UpdateBoard();
    if (chan == VPAD_CHAN_0 && buffers && count > 0 && SourceWanted()) {
        UpdateSource();
        if (sourceChan >= 0) {
            VPADReadError error = VPAD_READ_INVALID_CONTROLLER;
            int32_t n = GamepadConverted() ? 0 : real_VPADRead(chan, buffers, count, &error);
            if (n <= 0 && error == VPAD_READ_INVALID_CONTROLLER) {
                WriteIdleGamepad(buffers[0]);
                n = 1;
                error = VPAD_READ_SUCCESS;
            }
            if (n > 0) MergeSource(buffers, n);
            if (n > 0 && useBoard) ApplyBoard(buffers, n);
            if (outError) *outError = error;
            return n;
        }
        resyncMergedHold = true;
    }

    if (chan == VPAD_CHAN_0 && GamepadConverted()) {
        if (buffers) memset(buffers, 0, sizeof(VPADStatus) * count);
        if (outError) *outError = VPAD_READ_NO_SAMPLES;
        return 0;
    }

    const int32_t n = real_VPADRead(chan, buffers, count, outError);
    if (n > 0 && useBoard) ApplyBoard(buffers, n);
    // Track what is held in the config menu, so it is not seen as a new press once it closes
    if (configMenuOpen && chan == VPAD_CHAN_0 && buffers && n > 0) prevGamepadHold = GamepadHold(buffers[0]);
    return n;
}

DECL_FUNCTION(int32_t, KPADRead, KPADChan chan, KPADStatus *data, uint32_t size) {
    KPADError err;
    return my_KPADReadEx(chan, data, size, &err);
}

// Only handles the GamePad and GameCube controllers for now, others are passed through unchanged
DECL_FUNCTION(void, WPADRead, WPADChan chan, void *buffer) {
    if (buffer && IsGcChan(chan)) {
        ++gcWpadReads;
        ReadRawGc(chan, buffer);
        return;
    }
    if (!IsGamepadChan(chan) || !buffer) {
        CtlCall("WPADRead: channel", chan, CTL_NONE, CTL_NONE, __builtin_return_address(0));
        real_WPADRead(chan, buffer);
        return;
    }

    VPADStatus sample;
    VPADReadError vpadError = VPAD_READ_SUCCESS;
    const int32_t n = real_VPADRead(VPAD_CHAN_0, &sample, 1, &vpadError);
    if (n > 0 && vpadError == VPAD_READ_SUCCESS) lastGamepad = sample;

    // No new sample yet just means that nothing changed, so repeat the last one
    WriteRawGamepadSample(buffer, lastGamepad);
    if (vpadError == VPAD_READ_INVALID_CONTROLLER) {
        auto *core = (WPADStatus *) buffer;
        core->extensionType = WPAD_EXT_DEV_NOT_FOUND;
        core->error = -1;
    }
}

DECL_FUNCTION(void, WPADControlMotor, WPADChan chan, BOOL enabled) {
    if (IsGcChan(chan)) {
        GcRumble(chan, enabled && WPADIsMotorEnabled());
        return;
    }
    if (!IsGamepadChan(chan)) {
        real_WPADControlMotor(chan, enabled);
        return;
    }
    static uint8_t pattern[15] = {0xFF, 0xFF};
    if (enabled && WPADIsMotorEnabled()) {
        VPADControlMotor(VPAD_CHAN_0, pattern, 2);
    } else {
        VPADStopMotor(VPAD_CHAN_0);
    }
}

DECL_FUNCTION(uint8_t, WPADGetBatteryLevel, WPADChan chan) {
    if (IsGcChan(chan)) return 4;           // full
    if (!IsGamepadChan(chan)) return real_WPADGetBatteryLevel(chan);
    return lastGamepad.battery / 0x30;      // full is 0xC0 on the GamePad and 4 here
}

WUPS_MUST_REPLACE(KPADReadEx, WUPS_LOADER_LIBRARY_PADSCORE, KPADReadEx);
WUPS_MUST_REPLACE(KPADRead,   WUPS_LOADER_LIBRARY_PADSCORE, KPADRead);

WUPS_MUST_REPLACE(WPADProbe,         WUPS_LOADER_LIBRARY_PADSCORE, WPADProbe);
WUPS_MUST_REPLACE(WPADSetDataFormat, WUPS_LOADER_LIBRARY_PADSCORE, WPADSetDataFormat);
WUPS_MUST_REPLACE(WPADGetDataFormat, WUPS_LOADER_LIBRARY_PADSCORE, WPADGetDataFormat);

WUPS_MUST_REPLACE(WPADRead,            WUPS_LOADER_LIBRARY_PADSCORE, WPADRead);
WUPS_MUST_REPLACE(WPADControlMotor,    WUPS_LOADER_LIBRARY_PADSCORE, WPADControlMotor);
WUPS_MUST_REPLACE(WPADGetBatteryLevel, WUPS_LOADER_LIBRARY_PADSCORE, WPADGetBatteryLevel);

WUPS_MUST_REPLACE(VPADRead, WUPS_LOADER_LIBRARY_VPAD, VPADRead);

WUPS_MUST_REPLACE(KPADInitEx,              WUPS_LOADER_LIBRARY_PADSCORE, KPADInitEx);
WUPS_MUST_REPLACE(WPADEnableWiiRemote, WUPS_LOADER_LIBRARY_PADSCORE, WPADEnableWiiRemote);
WUPS_MUST_REPLACE(WPADDisconnect, WUPS_LOADER_LIBRARY_PADSCORE, WPADDisconnect);
WUPS_MUST_REPLACE(KPADDisableMpls, WUPS_LOADER_LIBRARY_PADSCORE, KPADDisableMpls);
WUPS_MUST_REPLACE(KPADEnableMpls, WUPS_LOADER_LIBRARY_PADSCORE, KPADEnableMpls);
WUPS_MUST_REPLACE(KPADReset, WUPS_LOADER_LIBRARY_PADSCORE, KPADReset);
WUPS_MUST_REPLACE(VPADSetGyroAngle,        WUPS_LOADER_LIBRARY_VPAD, VPADSetGyroAngle);
WUPS_MUST_REPLACE(VPADSetGyroDirection,    WUPS_LOADER_LIBRARY_VPAD, VPADSetGyroDirection);
WUPS_MUST_REPLACE(VPADSetGyroDirectionMag, WUPS_LOADER_LIBRARY_VPAD, VPADSetGyroDirectionMag);
