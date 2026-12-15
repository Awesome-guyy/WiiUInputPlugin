#include <wups.h>
#include <wups/config/WUPSConfigItemBoolean.h>
#include <wups/config_api.h>
#include <padscore/wpad.h>
#include <padscore/kpad.h>
#include <cstdint>
#include <string_view>

WUPS_PLUGIN_NAME("WiiUInputPlugin");
WUPS_PLUGIN_DESCRIPTION("Classic Controller to sideways Wii Remote. Based on gamepadtopro by capitalistspz");
WUPS_PLUGIN_VERSION("v0.5.0");
WUPS_PLUGIN_AUTHOR("awesome, capitalistspz");
WUPS_PLUGIN_LICENSE("MIT");

WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("WiiUInputPlugin");

#define ENABLE_CONFIG_ID   "enabled"
#define REMAP_CONFIG_ID    "ccremap"

// Settings (saved between sessions)
static bool pluginEnabled = true;
static bool ccRemapEnabled = true;

// While the config menu is open, pass real input through so the menu navigates normally
static bool configMenuOpen = false;

static uint32_t prevHold[7] = {};

constexpr float STICK_THRESHOLD = 0.5f;

static bool ShouldConvert() {
    return pluginEnabled && ccRemapEnabled && !configMenuOpen;
}

static uint32_t StickToDpad(float x, float y) {
    uint32_t out = 0;
    if (y >  STICK_THRESHOLD) out |= WPAD_BUTTON_RIGHT; // stick up
    if (y < -STICK_THRESHOLD) out |= WPAD_BUTTON_LEFT;  // stick down
    if (x < -STICK_THRESHOLD) out |= WPAD_BUTTON_UP;    // stick left
    if (x >  STICK_THRESHOLD) out |= WPAD_BUTTON_DOWN;  // stick right
    return out;
}

static uint32_t ConvertHold(const KPADStatus &k) {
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

// ---- Config menu ----

void boolItemChanged(ConfigItemBoolean *item, bool newValue) {
    if (std::string_view(ENABLE_CONFIG_ID) == item->identifier) {
        pluginEnabled = newValue;
        WUPSStorageAPI::Store(item->identifier, newValue);
    }
    if (std::string_view(REMAP_CONFIG_ID) == item->identifier) {
        ccRemapEnabled = newValue;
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

        root.add(WUPSConfigItemBoolean::Create(REMAP_CONFIG_ID, "Classic Controller Remapping",
                                               true, ccRemapEnabled,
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
    WUPSStorageAPI::GetOrStoreDefault(REMAP_CONFIG_ID, ccRemapEnabled, true);
    WUPSStorageAPI::SaveStorage();
}

// ---- Hooks ----

DECL_FUNCTION(int32_t, KPADReadEx, KPADChan chan, KPADStatus *data, uint32_t size, KPADError *err) {
    int32_t n = real_KPADReadEx(chan, data, size, err);
    if (!ShouldConvert() || n <= 0 || chan < 0 || chan > 6) return n;

    uint32_t prev = prevHold[chan];
    for (int i = n - 1; i >= 0; --i) {          // oldest to newest
        if (data[i].extensionType != WPAD_EXT_CLASSIC) continue;
        uint32_t hold = ConvertHold(data[i]);
        data[i].hold    = hold;
        data[i].trigger = hold & ~prev;
        data[i].release = ~hold & prev;
        data[i].extensionType = WPAD_EXT_CORE;
        data[i].format        = WPAD_FMT_CORE;
        prev = hold;
    }
    prevHold[chan] = prev;
    return n;
}

DECL_FUNCTION(int32_t, KPADRead, KPADChan chan, KPADStatus *data, uint32_t size) {
    KPADError err;
    return my_KPADReadEx(chan, data, size, &err);
}

WUPS_MUST_REPLACE(KPADReadEx, WUPS_LOADER_LIBRARY_PADSCORE, KPADReadEx);
WUPS_MUST_REPLACE(KPADRead,   WUPS_LOADER_LIBRARY_PADSCORE, KPADRead);
