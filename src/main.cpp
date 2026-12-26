#include <wups.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <wups/config_api.h>
#include <padscore/wpad.h>
#include <padscore/kpad.h>
#include <coreinit/time.h>
#include <dirent.h>
#include <strings.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include "layout.h"
#include "padscore_extra.h"

WUPS_PLUGIN_NAME("WiiUInputPlugin");
WUPS_PLUGIN_DESCRIPTION("Classic Controller and Nunchuk to sideways Wii Remote or Pro Controller. Based on gamepadtopro by capitalistspz");
WUPS_PLUGIN_VERSION("v1.0.0");
WUPS_PLUGIN_AUTHOR("awesome, capitalistspz");
WUPS_PLUGIN_LICENSE("MIT");

WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("WiiUInputPlugin");

#define ENABLE_CONFIG_ID  "enabled"
#define CCMODE_CONFIG_ID  "ccmode"
#define NCMODE_CONFIG_ID  "ncmode"
#define LAYOUT_CONFIG_ID  "layout"

#define LAYOUT_FOLDER "fs:/vol/external01/WiiUInputPlugin/Layouts/"

// Same three choices for both devices
enum Mode { MODE_OFF = 0, MODE_SIDEWAYS = 1, MODE_PRO = 2 };

// Settings (saved between sessions)
static bool pluginEnabled = true;
static int  ccMode = MODE_SIDEWAYS;   // Classic Controller
static int  ncMode = MODE_SIDEWAYS;   // Wii Remote + Nunchuk
static std::string layoutFile;        // file name inside LAYOUT_FOLDER, empty = built-in

static int layoutResult = 0;          // what LayoutLoad returned last

// While the config menu is open, pass real input through so the menu navigates normally
static bool configMenuOpen = false;

static uint32_t prevHold[7] = {};      // sideways remote state
static uint32_t prevProHold[7] = {};   // pro controller state

// Pro-mode format faking
static WPADDataFormat gameFormat[7] = {};
static bool formatForced[7] = {};

constexpr float STICK_THRESHOLD = 0.5f;

// Fake shake: how hard (in g, added to each axis) and how often it changes direction
constexpr float SHAKE_STRENGTH = 2.5f;
constexpr uint32_t SHAKE_FLIP_MS = 33;

static bool ShouldConvert() {
    return pluginEnabled && !configMenuOpen;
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

// Makes the sample look like the remote is being shaken
static void ApplyShake(KPADStatus &k) {
    const bool flip = (OSTicksToMilliseconds(OSGetSystemTime()) / SHAKE_FLIP_MS) & 1;
    const float s = flip ? SHAKE_STRENGTH : -SHAKE_STRENGTH;
    k.acc.x += s;
    k.acc.y += s;
    k.acc.z += s;
    k.accMagnitude = sqrtf(k.acc.x * k.acc.x + k.acc.y * k.acc.y + k.acc.z * k.acc.z);
    k.accVariation = 2.0f * SHAKE_STRENGTH;
}

// Rewrites the sample as a Wii Remote with nothing plugged in
static void WriteSidewaysSample(KPADStatus &k, uint32_t hold, uint32_t prev) {
    if (hold & LAYOUT_SHAKE) ApplyShake(k);
    hold &= ~LAYOUT_SHAKE;
    prev &= ~LAYOUT_SHAKE;

    k.hold    = hold;
    k.trigger = hold & ~prev;
    k.release = ~hold & prev;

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

// ---- Config menu ----

static const WUPSConfigItemMultipleValues::ValuePair kModeValues[] = {
    {MODE_OFF,      "None"},
    {MODE_SIDEWAYS, "Sideways Remote"},
    {MODE_PRO,      "Pro Controller"},
};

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
        root.add(WUPSConfigItemMultipleValues::CreateFromIndex(
                LAYOUT_CONFIG_ID, "Button layout", 0, current,
                layoutValues, &layoutItemChanged));

        if (layoutResult == LAYOUT_NOT_FOUND) {
            root.add(WUPSConfigItemStub::Create("Layout file not found, using Built-in"));
        } else if (layoutResult > 0) {
            root.add(WUPSConfigItemStub::Create("Layout lines skipped (mistakes): " + std::to_string(layoutResult)));
        }
    } catch (std::exception &e) {
        return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
    }

    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}

void ConfigMenuClosedCallback() {
    WUPSStorageAPI::SaveStorage();
    LoadLayout();   // also picks up edits to the file
    configMenuOpen = false;
}

INITIALIZE_PLUGIN() {
    WUPSConfigAPIOptionsV1 configOptions = {.name = "WiiUInputPlugin"};
    WUPSConfigAPI_Init(configOptions, ConfigMenuOpenedCallback, ConfigMenuClosedCallback);

    WUPSStorageAPI::GetOrStoreDefault(ENABLE_CONFIG_ID, pluginEnabled, true);
    WUPSStorageAPI::GetOrStoreDefault(CCMODE_CONFIG_ID, ccMode, (int) MODE_SIDEWAYS);
    WUPSStorageAPI::GetOrStoreDefault(NCMODE_CONFIG_ID, ncMode, (int) MODE_SIDEWAYS);
    WUPSStorageAPI::GetOrStoreDefault(LAYOUT_CONFIG_ID, layoutFile, std::string());
    WUPSStorageAPI::SaveStorage();

    LayoutReset();
}

// The plugin stays loaded between games, so start each one clean
ON_APPLICATION_START() {
    configMenuOpen = false;
    memset(prevHold, 0, sizeof(prevHold));
    memset(prevProHold, 0, sizeof(prevProHold));
    ForgetForcedFormats();
    LoadLayout();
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
    if (n <= 0 || chan < 0 || chan > 6) return n;

    // Buttons are tracked even while real input is passed through, so that a button
    // held while the config menu closes is not seen as a new press
    const bool convert = ShouldConvert();
    uint32_t &prev  = prevHold[chan];
    uint32_t &prevP = prevProHold[chan];

    for (int i = n - 1; i >= 0; --i) {          // oldest to newest
        KPADStatus &k = data[i];
        const bool isClassic = IsClassic(k.extensionType);
        int mode = isClassic ? ccMode : IsNunchuk(k.extensionType) ? ncMode : MODE_OFF;
        // WPADProbe does not fake a Pro Controller while MotionPlus is on, so don't do it here either
        if (mode == MODE_PRO && k.extensionType != WPAD_EXT_CLASSIC && k.extensionType != WPAD_EXT_NUNCHUK) mode = MODE_OFF;

        if (mode == MODE_PRO) {
            const ProInput in = isClassic ? ProFromClassic(k) : ProFromNunchuk(k);
            if (convert) WriteProSample(k, in, prevP);
            prevP = in.hold;
            prev  = 0;
        } else if (mode == MODE_SIDEWAYS) {
            const uint32_t hold = isClassic ? SidewaysFromClassic(k) : SidewaysFromNunchuk(k);
            if (convert) WriteSidewaysSample(k, hold, prev);
            prev  = hold;
            prevP = 0;
        } else {
            prev  = 0;
            prevP = 0;
        }
    }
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
