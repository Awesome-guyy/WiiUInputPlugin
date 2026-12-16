#include <wups.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemIntegerRange.h>
#include <wups/config_api.h>
#include <padscore/wpad.h>
#include <padscore/kpad.h>
#include <cstdint>
#include <cstring>
#include <string_view>
#include "padscore_extra.h"

WUPS_PLUGIN_NAME("WiiUInputPlugin");
WUPS_PLUGIN_DESCRIPTION("Classic Controller to sideways Wii Remote or Pro Controller, Nunchuk to sideways Wii Remote. Based on gamepadtopro by capitalistspz");
WUPS_PLUGIN_VERSION("v0.7.0");
WUPS_PLUGIN_AUTHOR("awesome, capitalistspz");
WUPS_PLUGIN_LICENSE("MIT");

WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("WiiUInputPlugin");

#define ENABLE_CONFIG_ID   "enabled"
#define CCMODE_CONFIG_ID   "ccmode"
#define NUNCHUK_CONFIG_ID  "ncremap"

enum ClassicMode { CC_OFF = 0, CC_SIDEWAYS = 1, CC_PRO = 2 };

// Settings (saved between sessions)
static bool pluginEnabled = true;
static int  ccMode = CC_SIDEWAYS;
static bool nunchukEnabled = true;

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

static bool ProActive() {
    return ShouldConvert() && ccMode == CC_PRO;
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

// Rewrites a Classic sample into a Pro Controller sample, in place.
// Returns the new Pro hold state (used as "previous" for the next sample).
static uint32_t BuildProSample(KPADStatus &k, uint32_t prevPro) {
    // Read everything from the Classic data FIRST: classic and pro share a union
    const uint32_t c = k.classic.hold;
    const bool home = (c & WPAD_CLASSIC_BUTTON_HOME) || (k.hold & WPAD_BUTTON_HOME);
    const float lx = k.classic.leftStick.x,  ly = k.classic.leftStick.y;
    const float rx = k.classic.rightStick.x, ry = k.classic.rightStick.y;

    uint32_t p = 0;

    // Face buttons and D-pad: same layout, straight across
    if (c & WPAD_CLASSIC_BUTTON_A) p |= WPAD_PRO_BUTTON_A;
    if (c & WPAD_CLASSIC_BUTTON_B) p |= WPAD_PRO_BUTTON_B;
    if (c & WPAD_CLASSIC_BUTTON_X) p |= WPAD_PRO_BUTTON_X;
    if (c & WPAD_CLASSIC_BUTTON_Y) p |= WPAD_PRO_BUTTON_Y;

    if (c & WPAD_CLASSIC_BUTTON_UP)    p |= WPAD_PRO_BUTTON_UP;
    if (c & WPAD_CLASSIC_BUTTON_DOWN)  p |= WPAD_PRO_BUTTON_DOWN;
    if (c & WPAD_CLASSIC_BUTTON_LEFT)  p |= WPAD_PRO_BUTTON_LEFT;
    if (c & WPAD_CLASSIC_BUTTON_RIGHT) p |= WPAD_PRO_BUTTON_RIGHT;

    // Shoulders and triggers
    if (c & WPAD_CLASSIC_BUTTON_L)  p |= WPAD_PRO_TRIGGER_L;
    if (c & WPAD_CLASSIC_BUTTON_R)  p |= WPAD_PRO_TRIGGER_R;
    if (c & WPAD_CLASSIC_BUTTON_ZL) p |= WPAD_PRO_TRIGGER_ZL;
    if (c & WPAD_CLASSIC_BUTTON_ZR) p |= WPAD_PRO_TRIGGER_ZR;

    // Plus / Minus / Home
    if (c & WPAD_CLASSIC_BUTTON_PLUS)  p |= WPAD_PRO_BUTTON_PLUS;
    if (c & WPAD_CLASSIC_BUTTON_MINUS) p |= WPAD_PRO_BUTTON_MINUS;
    if (home)                          p |= WPAD_PRO_BUTTON_HOME;

    // Digital stick directions (menus use these)
    if (lx < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_LEFT;
    if (lx >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_RIGHT;
    if (ly < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_DOWN;
    if (ly >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_L_EMULATION_UP;
    if (rx < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_LEFT;
    if (rx >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_RIGHT;
    if (ry < -STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_DOWN;
    if (ry >  STICK_THRESHOLD) p |= WPAD_PRO_STICK_R_EMULATION_UP;

    // (L3 / R3 stick clicks intentionally not mapped yet)

    // Now it's safe to wipe the union and write Pro data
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

// ---- Config menu ----

void boolItemChanged(ConfigItemBoolean *item, bool newValue) {
    if (std::string_view(ENABLE_CONFIG_ID) == item->identifier) {
        pluginEnabled = newValue;
        WUPSStorageAPI::Store(item->identifier, newValue);
    }
    if (std::string_view(NUNCHUK_CONFIG_ID) == item->identifier) {
        nunchukEnabled = newValue;
        WUPSStorageAPI::Store(item->identifier, newValue);
    }
}

void modeItemChanged(ConfigItemIntegerRange *item, int newValue) {
    if (std::string_view(CCMODE_CONFIG_ID) == item->identifier) {
        ccMode = newValue;
        WUPSStorageAPI::Store(item->identifier, newValue);
    }
}

WUPSConfigAPICallbackStatus ConfigMenuOpenedCallback(WUPSConfigCategoryHandle rootHandle) {
    configMenuOpen = true;
    WUPSConfigCategory root = WUPSConfigCategory(rootHandle);

    try {
        root.add(WUPSConfigItemBoolean::Create(ENABLE_CONFIG_ID, "WiiUInputPlugin",
                                               true, pluginEnabled,
                                               &boolItemChanged));

        root.add(WUPSConfigItemIntegerRange::Create(CCMODE_CONFIG_ID, "Classic: 0=Off 1=Sideways 2=Pro",
                                                    CC_SIDEWAYS, ccMode,
                                                    0, 2,
                                                    &modeItemChanged));

        root.add(WUPSConfigItemBoolean::Create(NUNCHUK_CONFIG_ID, "Nunchuk Remapping",
                                               true, nunchukEnabled,
                                               &boolItemChanged));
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
    WUPSStorageAPI::GetOrStoreDefault(CCMODE_CONFIG_ID, ccMode, (int) CC_SIDEWAYS);
    WUPSStorageAPI::GetOrStoreDefault(NUNCHUK_CONFIG_ID, nunchukEnabled, true);
    WUPSStorageAPI::SaveStorage();
}

// ---- Hooks ----

// Pro mode: tell the game a Pro Controller is attached instead of a Classic
DECL_FUNCTION(int32_t, WPADProbe, WPADChan chan, WPADExtensionType *outExtensionType) {
    int32_t res = real_WPADProbe(chan, outExtensionType);
    if (ProActive() && res == 0 && outExtensionType && *outExtensionType == WPAD_EXT_CLASSIC) {
        *outExtensionType = WPAD_EXT_PRO_CONTROLLER;
    }
    return res;
}

static bool IsClassicAttached(WPADChan chan) {
    WPADExtensionType ext;
    return real_WPADProbe(chan, &ext) == 0 && ext == WPAD_EXT_CLASSIC;
}

// Pro mode: the game asks for Pro format, but the hardware must keep sending Classic data
DECL_FUNCTION(int32_t, WPADSetDataFormat, WPADChan chan, WPADDataFormat fmt) {
    if (chan >= 0 && chan <= 6) {
        if (ProActive() && fmt == WPAD_FMT_PRO_CONTROLLER && IsClassicAttached(chan)) {
            gameFormat[chan] = fmt;
            formatForced[chan] = true;
            return real_WPADSetDataFormat(chan, WPAD_FMT_CLASSIC);
        }
        formatForced[chan] = false;
    }
    return real_WPADSetDataFormat(chan, fmt);
}

DECL_FUNCTION(WPADDataFormat, WPADGetDataFormat, WPADChan chan) {
    if (ProActive() && chan >= 0 && chan <= 6 && formatForced[chan]) {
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

        if (isClassic && ccMode == CC_PRO) {
            prevP = BuildProSample(data[i], prevP);
            continue;
        }

        uint32_t hold;
        if (isClassic && ccMode == CC_SIDEWAYS) {
            hold = ConvertClassic(data[i]);
        } else if (nunchukEnabled && data[i].extensionType == WPAD_EXT_NUNCHUK) {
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
