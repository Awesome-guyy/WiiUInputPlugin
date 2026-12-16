#include <wups.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config_api.h>
#include <padscore/wpad.h>
#include <padscore/kpad.h>
#include <cstdint>
#include <cstring>
#include <string_view>
#include "padscore_extra.h"

WUPS_PLUGIN_NAME("WiiUInputPlugin");
WUPS_PLUGIN_DESCRIPTION("Classic Controller and Nunchuk to sideways Wii Remote or Pro Controller. Based on gamepadtopro by capitalistspz");
WUPS_PLUGIN_VERSION("v0.8.0");
WUPS_PLUGIN_AUTHOR("awesome, capitalistspz");
WUPS_PLUGIN_LICENSE("MIT");

WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("WiiUInputPlugin");

#define ENABLE_CONFIG_ID  "enabled"
#define CCMODE_CONFIG_ID  "ccmode"
#define NCMODE_CONFIG_ID  "ncmode"

// Same three choices for both devices
enum Mode { MODE_OFF = 0, MODE_SIDEWAYS = 1, MODE_PRO = 2 };

// Settings (saved between sessions)
static bool pluginEnabled = true;
static int  ccMode = MODE_SIDEWAYS;   // Classic Controller
static int  ncMode = MODE_SIDEWAYS;   // Wii Remote + Nunchuk

// While the config menu is open, pass real input through so the menu navigates normally
static bool configMenuOpen = false;

static uint32_t prevHold[7] = {};      // sideways remote state
static uint32_t prevProHold[7] = {};   // pro controller state

// Pro-mode format faking
static WPADDataFormat gameFormat[7] = {};
static bool formatForced[7] = {};

constexpr float STICK_THRESHOLD = 0.5f;

static bool ShouldConvert() {
    return pluginEnabled && !configMenuOpen;
}

// Which Pro-mode substitute (if any) applies to this extension type?
// Returns true and sets realFormat to what the hardware must really send.
static bool ProSubstitute(WPADExtensionType ext, WPADDataFormat &realFormat) {
    if (!ShouldConvert()) return false;
    if (ext == WPAD_EXT_CLASSIC && ccMode == MODE_PRO) { realFormat = WPAD_FMT_CLASSIC; return true; }
    if (ext == WPAD_EXT_NUNCHUK && ncMode == MODE_PRO) { realFormat = WPAD_FMT_NUNCHUK; return true; }
    return false;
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

static uint32_t ConvertClassic(const KPADStatus &k) {
    const uint32_t c = k.classic.hold;
    uint32_t out = k.hold & (WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS | WPAD_BUTTON_HOME);

    // D-pad, sideways
    if (c & WPAD_CLASSIC_BUTTON_UP)    out |= WPAD_BUTTON_RIGHT;
    if (c & WPAD_CLASSIC_BUTTON_DOWN)  out |= WPAD_BUTTON_LEFT;
    if (c & WPAD_CLASSIC_BUTTON_LEFT)  out |= WPAD_BUTTON_UP;
    if (c & WPAD_CLASSIC_BUTTON_RIGHT) out |= WPAD_BUTTON_DOWN;

    // Face buttons
    if (c & WPAD_CLASSIC_BUTTON_A) out |= WPAD_BUTTON_2;
    if (c & WPAD_CLASSIC_BUTTON_B) out |= WPAD_BUTTON_1;
    if (c & WPAD_CLASSIC_BUTTON_X) out |= WPAD_BUTTON_A;
    if (c & WPAD_CLASSIC_BUTTON_Y) out |= WPAD_BUTTON_B;

    // Plus / Minus
    if (c & WPAD_CLASSIC_BUTTON_PLUS)  out |= WPAD_BUTTON_PLUS;
    if (c & WPAD_CLASSIC_BUTTON_MINUS) out |= WPAD_BUTTON_MINUS;

    // Left stick as D-pad
    out |= StickToDpad(k.classic.leftStick.x, k.classic.leftStick.y);

    return out;
}

static uint32_t ConvertNunchuk(const KPADStatus &k) {
    const uint32_t h = k.hold;   // remote buttons, plus C and Z from the Nunchuk
    uint32_t out = h & (WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS | WPAD_BUTTON_HOME);

    // Remote A/B -> 2/1
    if (h & WPAD_BUTTON_A) out |= WPAD_BUTTON_2;
    if (h & WPAD_BUTTON_B) out |= WPAD_BUTTON_1;

    // Nunchuk C/Z -> A/B
    if (h & WPAD_BUTTON_C) out |= WPAD_BUTTON_A;
    if (h & WPAD_BUTTON_Z) out |= WPAD_BUTTON_B;

    // Nunchuk stick as sideways D-pad
    out |= StickToDpad(k.nunchuk.stick.x, k.nunchuk.stick.y);

    return out;
}

// Wipes the sample and writes it as a Pro Controller sample.
// Callers must read everything they need BEFORE calling (the extension data shares a union).
static uint32_t FinishProSample(KPADStatus &k, uint32_t p,
                                float lx, float ly, float rx, float ry,
                                uint32_t prevPro) {
    // Digital stick directions (menus use these)
    if (lx < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_LEFT;
    if (lx >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_RIGHT;
    if (ly < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_DOWN;
    if (ly >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_UP;
    if (rx < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_LEFT;
    if (rx >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_RIGHT;
    if (ry < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_DOWN;
    if (ry >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_UP;

    memset(&k, 0, sizeof(KPADStatus));
    k.pro.hold    = p;
    k.pro.trigger = p & ~prevPro;
    k.pro.release = ~p & prevPro;
    k.pro.leftStick.x  = lx;
    k.pro.leftStick.y  = ly;
    k.pro.rightStick.x = rx;
    k.pro.rightStick.y = ry;
    k.pro.charging = false;
    k.pro.wired    = false;
    k.extensionType = WPAD_EXT_PRO_CONTROLLER;
    k.format        = WPAD_FMT_PRO_CONTROLLER;
    k.error         = KPAD_ERROR_OK;

    return p;
}

static uint32_t BuildProFromClassic(KPADStatus &k, uint32_t prevPro) {
    const uint32_t c = k.classic.hold;
    const bool home = (c & WPAD_CLASSIC_BUTTON_HOME) || (k.hold & WPAD_BUTTON_HOME);
    const float lx = k.classic.leftStick.x,  ly = k.classic.leftStick.y;
    const float rx = k.classic.rightStick.x, ry = k.classic.rightStick.y;

    uint32_t p = 0;

    if (c & WPAD_CLASSIC_BUTTON_A) p |= WPAD_PRO_BUTTON_A;
    if (c & WPAD_CLASSIC_BUTTON_B) p |= WPAD_PRO_BUTTON_B;
    if (c & WPAD_CLASSIC_BUTTON_X) p |= WPAD_PRO_BUTTON_X;
    if (c & WPAD_CLASSIC_BUTTON_Y) p |= WPAD_PRO_BUTTON_Y;

    if (c & WPAD_CLASSIC_BUTTON_UP)    p |= WPAD_PRO_BUTTON_UP;
    if (c & WPAD_CLASSIC_BUTTON_DOWN)  p |= WPAD_PRO_BUTTON_DOWN;
    if (c & WPAD_CLASSIC_BUTTON_LEFT)  p |= WPAD_PRO_BUTTON_LEFT;
    if (c & WPAD_CLASSIC_BUTTON_RIGHT) p |= WPAD_PRO_BUTTON_RIGHT;

    if (c & WPAD_CLASSIC_BUTTON_L)  p |= WPAD_PRO_TRIGGER_L;
    if (c & WPAD_CLASSIC_BUTTON_R)  p |= WPAD_PRO_TRIGGER_R;
    if (c & WPAD_CLASSIC_BUTTON_ZL) p |= WPAD_PRO_TRIGGER_ZL;
    if (c & WPAD_CLASSIC_BUTTON_ZR) p |= WPAD_PRO_TRIGGER_ZR;

    if (c & WPAD_CLASSIC_BUTTON_PLUS)  p |= WPAD_PRO_BUTTON_PLUS;
    if (c & WPAD_CLASSIC_BUTTON_MINUS) p |= WPAD_PRO_BUTTON_MINUS;
    if (home)                          p |= WPAD_PRO_BUTTON_HOME;

    // (L3 / R3 stick clicks intentionally not mapped yet)
    return FinishProSample(k, p, lx, ly, rx, ry, prevPro);
}

static uint32_t BuildProFromNunchuk(KPADStatus &k, uint32_t prevPro) {
    const uint32_t h = k.hold;
    const float lx = k.nunchuk.stick.x, ly = k.nunchuk.stick.y;

    uint32_t p = 0;

    if (h & WPAD_BUTTON_A) p |= WPAD_PRO_BUTTON_A;
    if (h & WPAD_BUTTON_B) p |= WPAD_PRO_BUTTON_B;
    if (h & WPAD_BUTTON_1) p |= WPAD_PRO_BUTTON_X;
    if (h & WPAD_BUTTON_2) p |= WPAD_PRO_BUTTON_Y;

    if (h & WPAD_BUTTON_UP)    p |= WPAD_PRO_BUTTON_UP;
    if (h & WPAD_BUTTON_DOWN)  p |= WPAD_PRO_BUTTON_DOWN;
    if (h & WPAD_BUTTON_LEFT)  p |= WPAD_PRO_BUTTON_LEFT;
    if (h & WPAD_BUTTON_RIGHT) p |= WPAD_PRO_BUTTON_RIGHT;

    if (h & WPAD_BUTTON_C) p |= WPAD_PRO_TRIGGER_L;
    if (h & WPAD_BUTTON_Z) p |= WPAD_PRO_TRIGGER_ZL;

    if (h & WPAD_BUTTON_PLUS)  p |= WPAD_PRO_BUTTON_PLUS;
    if (h & WPAD_BUTTON_MINUS) p |= WPAD_PRO_BUTTON_MINUS;
    if (h & WPAD_BUTTON_HOME)  p |= WPAD_PRO_BUTTON_HOME;

    return FinishProSample(k, p, lx, ly, 0.0f, 0.0f, prevPro);
}

// ---- Config menu ----

static const WUPSConfigItemMultipleValues::ValuePair kModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_SIDEWAYS, "Sideways Remote"},
    {MODE_PRO,      "Pro Controller"},
};

void boolItemChanged(ConfigItemBoolean *item, bool newValue) {
    if (std::string_view(ENABLE_CONFIG_ID) == item->identifier) {
        pluginEnabled = newValue;
        WUPSStorageAPI::Store(item->identifier, newValue);
    }
}

void modeItemChanged(ConfigItemMultipleValues *item, uint32_t newValue) {
    if (std::string_view(CCMODE_CONFIG_ID) == item->identifier) {
        ccMode = (int) newValue;
        WUPSStorageAPI::Store(item->identifier, ccMode);
    }
    if (std::string_view(NCMODE_CONFIG_ID) == item->identifier) {
        ncMode = (int) newValue;
        WUPSStorageAPI::Store(item->identifier, ncMode);
    }
}

WUPSConfigAPICallbackStatus ConfigMenuOpenedCallback(WUPSConfigCategoryHandle rootHandle) {
    configMenuOpen = true;
    WUPSConfigCategory root = WUPSConfigCategory(rootHandle);

    try {
        root.add(WUPSConfigItemBoolean::Create(ENABLE_CONFIG_ID, "WiiUInputPlugin",
                                               true, pluginEnabled,
                                               &boolItemChanged));

        root.add(WUPSConfigItemMultipleValues::CreateFromValue(
                CCMODE_CONFIG_ID, "Classic Controller as",
                (int32_t) MODE_SIDEWAYS, (int32_t) ccMode,
                kModeValues, &modeItemChanged));

        root.add(WUPSConfigItemMultipleValues::CreateFromValue(
                NCMODE_CONFIG_ID, "Wii Remote + Nunchuk as",
                (int32_t) MODE_SIDEWAYS, (int32_t) ncMode,
                kModeValues, &modeItemChanged));
    } catch (std::exception &e) {
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }

    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void ConfigMenuClosedCallback() {
    WUPSStorageAPI::SaveStorage();
    configMenuOpen = false;
}

INITIALIZE_PLUGIN() {
    WUPSConfigAPIOptionsV1 configOptions = {.name = "WiiUInputPlugin"};
    WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);

    WUPSStorageAPI::GetOrStoreDefault(ENABLE_CONFIG_ID, pluginEnabled, true);
    WUPSStorageAPI::GetOrStoreDefault(CCMODE_CONFIG_ID, ccMode, (int) MODE_SIDEWAYS);
    WUPSStorageAPI::GetOrStoreDefault(NCMODE_CONFIG_ID, ncMode, (int) MODE_SIDEWAYS);
    WUPSStorageAPI::SaveStorage();
}

// ---- Hooks ----

// Pro mode: tell the game a Pro Controller is attached instead of the real extension
DECL_FUNCTION(WPADError, WPADProbe, WPADChan chan, WPADExtensionType *outExtensionType) {
    WPADError res = real_WPADProbe(chan, outExtensionType);
    WPADDataFormat unused;
    if (res == 0 && outExtensionType && ProSubstitute(*outExtensionType, unused)) {
        *outExtensionType = WPAD_EXT_PRO_CONTROLLER;
    }
    return res;
}

// Pro mode: the game asks for Pro format, but the hardware must keep sending the real format
DECL_FUNCTION(WPADError, WPADSetDataFormat, WPADChan chan, WPADDataFormat fmt) {
    if (chan >= 0 && chan <= 6) {
        if (fmt == WPAD_FMT_PRO_CONTROLLER) {
            WPADExtensionType ext;
            WPADDataFormat realFmt;
            if (real_WPADProbe(chan, &ext) == 0 && ProSubstitute(ext, realFmt)) {
                gameFormat[chan] = fmt;
                formatForced[chan] = true;
                return real_WPADSetDataFormat(chan, realFmt);
            }
        }
        formatForced[chan] = false;
    }
    return real_WPADSetDataFormat(chan, fmt);
}

DECL_FUNCTION(WPADDataFormat, WPADGetDataFormat, WPADChan chan) {
    if (ShouldConvert() && chan >= 0 && chan <= 6 && formatForced[chan]) {
        return gameFormat[chan];
    }
    return real_WPADGetDataFormat(chan);
}

DECL_FUNCTION(int32_t, KPADReadEx, KPADChan chan, KPADStatus *data, uint32_t size, KPADError *err) {
    int32_t n = real_KPADReadEx(chan, data, size, err);
    if (!ShouldConvert() || n <= 0 || chan < 0 || chan > 6) return n;

    uint32_t prev = prevHold[chan];
    uint32_t prevP = prevProHold[chan];
    for (int i = n - 1; i >= 0; --i) {          // oldest to newest
        const bool isClassic = data[i].extensionType == WPAD_EXT_CLASSIC;
        const bool isNunchuk = data[i].extensionType == WPAD_EXT_NUNCHUK;

        if (isClassic && ccMode == MODE_PRO) {
            prevP = BuildProFromClassic(data[i], prevP);
            continue;
        }
        if (isNunchuk && ncMode == MODE_PRO) {
            prevP = BuildProFromNunchuk(data[i], prevP);
            continue;
        }

        uint32_t hold;
        if (isClassic && ccMode == MODE_SIDEWAYS) {
            hold = ConvertClassic(data[i]);
        } else if (isNunchuk && ncMode == MODE_SIDEWAYS) {
            hold = ConvertNunchuk(data[i]);
        } else {
            continue;
        }

        data[i].hold    = hold;
        data[i].trigger = hold & ~prev;
        data[i].release = ~hold & prev;
        data[i].extensionType = WPAD_EXT_CORE;
        data[i].format        = WPAD_FMT_CORE;
        prev = hold;
    }
    prevHold[chan] = prev;
    prevProHold[chan] = prevP;
    return n;
}

DECL_FUNCTION(int32_t, KPADRead, KPADChan chan, KPADStatus *data, uint32_t size) {
    KPADError err;
    return my_KPADReadEx(chan, data, size, &err);
}

WUPS_MUST_REPLACE(KPADReadEx, WUPS_LOADER_LIBRARY_PADSCORE, KPADReadEx);
WUPS_MUST_REPLACE(KPADRead,   WUPS_LOADER_LIBRARY_PADSCORE, KPADRead);

WUPS_MUST_REPLACE(WPADProbe,         WUPS_LOADER_LIBRARY_PADSCORE, WPADProbe);
WUPS_MUST_REPLACE(WPADSetDataFormat, WUPS_LOADER_LIBRARY_PADSCORE, WPADSetDataFormat);
WUPS_MUST_REPLACE(WPADGetDataFormat, WUPS_LOADER_LIBRARY_PADSCORE, WPADGetDataFormat);
