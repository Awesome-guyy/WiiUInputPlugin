#include "controllerlog.h"
#include <wups.h>
#include <coreinit/debug.h>
#include <coreinit/time.h>
#include <padscore/kpad.h>
#include <padscore/wpad.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

// ---- Recording ----
// Games call these functions from several threads, some of which must not wait.
// So nothing here waits: if two calls collide, one is only counted as missed.

struct Call {
    const char *what;
    int a, b, c;
    const void *caller;
    uint32_t count;
    OSTime first, last;
};
static Call calls[160];
static uint32_t callCount;

struct Change {
    OSTime time;
    int chan, result, extension;
};
static Change changes[96];
static uint32_t changeCount;

static std::atomic_flag busy = ATOMIC_FLAG_INIT;
static std::atomic<uint32_t> missed;

static uint64_t currentTitle;           // 0 = no game is running
static OSTime startTime;
static bool libraryStarted;
static std::atomic<bool> blockDisconnects;
static std::atomic<uint32_t> blocked, disconnectCalls, remotesOffCalls;

constexpr int CHANNELS = 7;
static int lastResult[CHANNELS], lastExtension[CHANNELS];

void CtlReset(uint64_t titleId) {
    currentTitle = titleId;
    if (titleId == 0) return;           // keep the log, the game is only closing
    callCount = changeCount = 0;
    missed = blocked = disconnectCalls = remotesOffCalls = 0;
    libraryStarted = false;
    startTime = OSGetSystemTime();
    for (int i = 0; i < CHANNELS; ++i) lastResult[i] = lastExtension[i] = CTL_NONE;
}

void CtlCall(const char *what, int a, int b, int c, const void *caller) {
    if (busy.test_and_set()) {
        ++missed;
        return;
    }
    const OSTime now = OSGetSystemTime();
    uint32_t i = 0;
    while (i < callCount && !(calls[i].what == what && calls[i].a == a && calls[i].b == b
                              && calls[i].c == c && calls[i].caller == caller)) ++i;
    if (i < callCount) {
        ++calls[i].count;
        calls[i].last = now;
    } else if (callCount < std::size(calls)) {
        calls[callCount++] = {what, a, b, c, caller, 1, now, now};
    } else {
        ++missed;
    }
    busy.clear();
}

// ---- Hooks ----

// The original function, the hook is in main.cpp
extern WPADError (*real_WPADProbe)(WPADChan, WPADExtensionType *) __attribute__((section(".data")));

#define CALLER __builtin_return_address(0)

DECL_FUNCTION(void, WPADInit) {
    CtlCall("WPADInit", CTL_NONE, CTL_NONE, CTL_NONE, CALLER);
    real_WPADInit();
    libraryStarted = true;
}

DECL_FUNCTION(void, WPADShutdown) {
    CtlCall("WPADShutdown", CTL_NONE, CTL_NONE, CTL_NONE, CALLER);
    libraryStarted = false;
    real_WPADShutdown();
}

DECL_FUNCTION(void, KPADShutdown) {
    CtlCall("KPADShutdown", CTL_NONE, CTL_NONE, CTL_NONE, CALLER);
    real_KPADShutdown();
}

DECL_FUNCTION(void, WPADDisconnect, WPADChan chan) {
    WPADExtensionType extension = WPAD_EXT_DEV_NOT_FOUND;
    const int result = real_WPADProbe(chan, &extension);
    ++disconnectCalls;
    CtlCall("WPADDisconnect: channel, probe result, extension", chan, result, result == 0 ? (int) extension : CTL_NONE, CALLER);
    if (blockDisconnects && currentTitle != 0) {
        ++blocked;
        return;
    }
    real_WPADDisconnect(chan);
}

DECL_FUNCTION(void, WPADEnableWiiRemote, BOOL enable) {
    CtlCall("WPADEnableWiiRemote: on", enable, CTL_NONE, CTL_NONE, CALLER);
    if (!enable) {
        ++remotesOffCalls;
        if (blockDisconnects && currentTitle != 0) {
            ++blocked;
            return;
        }
    }
    real_WPADEnableWiiRemote(enable);
}

DECL_FUNCTION(void, WPADEnableURCC, BOOL enable) {
    CtlCall("WPADEnableURCC (Pro Controllers): on", enable, CTL_NONE, CTL_NONE, CALLER);
    real_WPADEnableURCC(enable);
}

DECL_FUNCTION(BOOL, WPADSetAcceptConnection, BOOL accept) {
    CtlCall("WPADSetAcceptConnection: on", accept, CTL_NONE, CTL_NONE, CALLER);
    return real_WPADSetAcceptConnection(accept);
}

DECL_FUNCTION(void, WPADDisableBluetooth) {
    CtlCall("WPADDisableBluetooth", CTL_NONE, CTL_NONE, CTL_NONE, CALLER);
    real_WPADDisableBluetooth();
}

DECL_FUNCTION(void, WPADSetAutoSleepTime, uint8_t minutes) {
    CtlCall("WPADSetAutoSleepTime: minutes", minutes, CTL_NONE, CTL_NONE, CALLER);
    real_WPADSetAutoSleepTime(minutes);
}

DECL_FUNCTION(int32_t, KPADSetMaxControllers, uint32_t count) {
    const int32_t result = real_KPADSetMaxControllers(count);
    CtlCall("KPADSetMaxControllers: count, result", (int) count, result, CTL_NONE, CALLER);
    return result;
}

WUPS_MUST_REPLACE(WPADInit,                WUPS_LOADER_LIBRARY_PADSCORE, WPADInit);
WUPS_MUST_REPLACE(WPADShutdown,            WUPS_LOADER_LIBRARY_PADSCORE, WPADShutdown);
WUPS_MUST_REPLACE(KPADShutdown,            WUPS_LOADER_LIBRARY_PADSCORE, KPADShutdown);
WUPS_MUST_REPLACE(WPADDisconnect,          WUPS_LOADER_LIBRARY_PADSCORE, WPADDisconnect);
WUPS_MUST_REPLACE(WPADEnableWiiRemote,     WUPS_LOADER_LIBRARY_PADSCORE, WPADEnableWiiRemote);
WUPS_MUST_REPLACE(WPADEnableURCC,          WUPS_LOADER_LIBRARY_PADSCORE, WPADEnableURCC);
WUPS_MUST_REPLACE(WPADSetAcceptConnection, WUPS_LOADER_LIBRARY_PADSCORE, WPADSetAcceptConnection);
WUPS_MUST_REPLACE(WPADDisableBluetooth,    WUPS_LOADER_LIBRARY_PADSCORE, WPADDisableBluetooth);
WUPS_MUST_REPLACE(WPADSetAutoSleepTime,    WUPS_LOADER_LIBRARY_PADSCORE, WPADSetAutoSleepTime);
WUPS_MUST_REPLACE(KPADSetMaxControllers,   WUPS_LOADER_LIBRARY_PADSCORE, KPADSetMaxControllers);

// ---- Watching and saving ----

void CtlLibraryStarted() {
    libraryStarted = true;
}

void CtlWatch() {
    if (!libraryStarted || currentTitle == 0) return;
    static std::atomic_flag watching = ATOMIC_FLAG_INIT;
    if (watching.test_and_set()) return;
    for (int chan = 0; chan < CHANNELS; ++chan) {
        WPADExtensionType extension = WPAD_EXT_DEV_NOT_FOUND;
        const int result = real_WPADProbe((WPADChan) chan, &extension);
        if (result == WPAD_ERROR_NOT_READY) continue;       // busy for a moment, happens all the time
        const int shown = result == 0 ? (int) extension : CTL_NONE;
        if (result == lastResult[chan] && shown == lastExtension[chan]) continue;
        lastResult[chan] = result;
        lastExtension[chan] = shown;
        if (changeCount < std::size(changes)) changes[changeCount++] = {OSGetSystemTime(), chan, result, shown};
    }
    watching.clear();
}

void CtlBlockDisconnects(bool block) {
    blockDisconnects = block;
}

std::string CtlStatus() {
    if (currentTitle == 0) return "Controller log: start a game first";
    std::string text = "Disconnects by the game: " + std::to_string(disconnectCalls)
                     + ", remotes off: " + std::to_string(remotesOffCalls);
    if (blockDisconnects) text += ", blocked: " + std::to_string(blocked);
    return text;
}

static void PrintTime(FILE *file, OSTime time) {
    const int ms = (int) OSTicksToMilliseconds(time - startTime);
    fprintf(file, "%d.%03d s", ms / 1000, ms % 1000);
}

bool CtlSave(const char *path, const std::string &settings) {
    FILE *file = fopen(path, "w");
    if (!file) return false;

    fprintf(file, "Controller log, game %08X\n%s\n", (unsigned) currentTitle, CtlStatus().c_str());
    fprintf(file, "%s\n", settings.c_str());
    fprintf(file, "disconnects are %s\n", blockDisconnects ? "BLOCKED (test)" : "allowed");
    if (libraryStarted) fprintf(file, "Pro Controllers allowed: %d\n", (int) WPADIsEnabledURC());

    fprintf(file, "\nControllers (as the hardware reports them)\n");
    for (uint32_t i = 0; i < std::min<uint32_t>(changeCount, std::size(changes)); ++i) {
        const Change &c = changes[i];
        PrintTime(file, c.time);
        if (c.result == 0)                             fprintf(file, "  channel %d: connected, type %02X\n", c.chan, c.extension);
        else if (c.result == WPAD_ERROR_NO_CONTROLLER) fprintf(file, "  channel %d: no controller\n", c.chan);
        else                                           fprintf(file, "  channel %d: error %d\n", c.chan, c.result);
    }

    fprintf(file, "\nCalls (first time, last time, how often)\n");
    for (uint32_t i = 0; i < callCount; ++i) {
        const Call &c = calls[i];
        PrintTime(file, c.first);
        fprintf(file, " - ");
        PrintTime(file, c.last);
        fprintf(file, "  %ux  %s", (unsigned) c.count, c.what);
        for (int value : {c.a, c.b, c.c}) {
            if (value != CTL_NONE) fprintf(file, " %d", value);
        }
        if (c.caller) {
            // Tells the game's own calls from those the system libraries make
            char symbol[128] = {};
            OSGetSymbolName((uint32_t) (uintptr_t) c.caller, symbol, sizeof(symbol));
            symbol[sizeof(symbol) - 1] = '\0';
            fprintf(file, "  (from %s, %08X)", symbol[0] ? symbol : "?", (unsigned) (uintptr_t) c.caller);
        }
        fprintf(file, "\n");
    }
    if (missed > 0) fprintf(file, "%u calls not recorded\n", (unsigned) missed);
    fclose(file);
    return true;
}
