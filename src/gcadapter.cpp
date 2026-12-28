#include "gcadapter.h"
#include <coreinit/cache.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <nsyshid/hid.h>
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

// The USB library calls back on its own thread. Nothing there may wait or allocate memory,
// so everything is preallocated and the log is a fixed list.

constexpr uint16_t ADAPTER_VID = 0x057E;
constexpr uint16_t ADAPTER_PID = 0x0337;
constexpr uint8_t  REPORT_INPUT = 0x21;
constexpr uint8_t  COMMAND_START = 0x13;
constexpr uint8_t  COMMAND_RUMBLE = 0x11;     // followed by one byte per port, 1 = on
constexpr uint32_t RUMBLE_SIZE = 5;
constexpr uint32_t BUFFER_SIZE = 0x40;
constexpr int MAX_ERRORS_IN_A_ROW = 20;
constexpr int MAX_RUMBLE_ERRORS = 5;            // in a row, then rumble stays off until the adapter is replugged
constexpr int RUMBLE_STOP_MS = 50;              // how long to wait for the motors to stop when a game closes

// How far the sticks move from the middle. Slightly less than most controllers can do,
// so that worn sticks reach the edge too.
constexpr float STICK_RANGE = 95.0f;
constexpr float C_STICK_RANGE = 88.0f;
constexpr float STICK_DEAD_ZONE = 12.0f;
constexpr int TRIGGER_PRESSED = 180;            // counts as pressed even without the click at the end
constexpr int MAX_CENTER_OFFSET = 30;           // more than that means the stick was held while connecting

struct LogEntry {
    OSTime time;
    const char *format;     // nullptr: buttons pressed, a = port, b = buttons
    int a, b, c, d;
};
static LogEntry entries[256];
static std::atomic<uint32_t> entryCount;       // when full, new entries are dropped

struct PadSummary {
    bool seen;
    uint8_t type;
    uint16_t pressed;
    uint8_t rest[6], low[6], high[6];           // stick X/Y, C-stick X/Y, L, R
};
static PadSummary summary[4];
static GcPad pads[4];

// The same for the game's threads. One value each, so that no lock is needed.
constexpr uint32_t PAD_CONNECTED = 0x80000000;  // together with the buttons and triggers
static std::atomic<uint32_t> sharedButtons[4], sharedSticks[4], sharedCenter[4];

static uint32_t Pack(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (uint32_t) a << 24 | (uint32_t) b << 16 | (uint32_t) c << 8 | d;
}

static void ForgetPads() {
    memset(pads, 0, sizeof(pads));
    for (auto &buttons : sharedButtons) buttons = 0;
}

static HIDClient client;
static bool running = false;
static int startError = 0;
static uint8_t *txBuffer, *rxBuffer, *rumbleBuffer;            // the USB hardware needs them aligned
static uint32_t rxSize;
static OSTime resetTime;

static std::atomic<uint32_t> session;           // replies to an earlier start are ignored
static std::atomic<bool> attached, gaveUp;
static std::atomic<uint32_t> adapterHandle, reportCount, errorCount, otherDevices;

// Rumble: one bit per port. Only one command is on its way at a time, the newest state is sent after it.
static std::atomic<uint32_t> rumbleWanted, rumbleSent, rumbleCommands, rumbleErrors;
static std::atomic<bool> rumbleBusy;
static std::atomic<int> rumbleErrorsInARow;

static OSTime firstReportTime, lastReportTime;
static int errorsInARow, lastError;
static uint8_t firstReport[BUFFER_SIZE], lastOddReport[BUFFER_SIZE];
static uint32_t lastOddSize;

static void Log(const char *format, int a = 0, int b = 0, int c = 0, int d = 0) {
    const uint32_t i = entryCount.fetch_add(1);
    if (i < std::size(entries)) entries[i] = {OSGetSystemTime(), format, a, b, c, d};
}

bool GcParse(const uint8_t *report, uint32_t size, GcPad (&out)[4]) {
    if (size < GC_REPORT_SIZE || report[0] != REPORT_INPUT) return false;
    for (int i = 0; i < 4; ++i) {
        const uint8_t *p = report + 1 + i * 9;
        out[i] = {};
        out[i].connected = (p[0] & 0x30) != 0;      // 0x10 = wired, 0x20 = WaveBird
        if (!out[i].connected) continue;
        out[i].hold = p[1] | (p[2] & 0x0F) << 8;
        out[i].stickX = p[3];
        out[i].stickY = p[4];
        out[i].cX = p[5];
        out[i].cY = p[6];
        out[i].triggerL = p[7];
        out[i].triggerR = p[8];
    }
    return true;
}

static bool IsCurrent(uint32_t handle, void *context) {
    return attached && handle == adapterHandle && (uint32_t) (uintptr_t) context == session;
}

static void SendRumble();

static void RumbleFailed(int error) {
    ++rumbleErrors;
    if (++rumbleErrorsInARow == 1) Log("rumble error %d", error);
    if (rumbleErrorsInARow == MAX_RUMBLE_ERRORS) Log("gave up on rumble");
}

static void RumbleDone(uint32_t handle, int32_t error, uint8_t *, uint32_t, void *context) {
    if (!IsCurrent(handle, context)) return;
    if (error == 0) {
        rumbleErrorsInARow = 0;
    } else {
        rumbleSent = ~0u;       // unknown, so send the state again
        RumbleFailed(error);
    }
    rumbleBusy = false;
    SendRumble();
}

// Sends the wanted state if it isn't the current one. Does not wait, any thread can call it.
static void SendRumble() {
    while (rumbleWanted != rumbleSent) {
        // Before the first report the adapter may still be starting
        if (!attached || !rumbleBuffer || reportCount == 0 || rumbleErrorsInARow >= MAX_RUMBLE_ERRORS) return;
        if (rumbleBusy.exchange(true)) return;      // RumbleDone continues

        const uint32_t wanted = rumbleWanted;
        rumbleBuffer[0] = COMMAND_RUMBLE;
        for (int i = 0; i < 4; ++i) rumbleBuffer[1 + i] = wanted >> i & 1;
        DCFlushRange(rumbleBuffer, BUFFER_SIZE);
        rumbleSent = wanted;
        if (rumbleCommands++ == 0) Log("first rumble command, ports %X", wanted);
        const int32_t res = HIDWrite(adapterHandle, rumbleBuffer, RUMBLE_SIZE, RumbleDone, (void *) (uintptr_t) session.load());
        if (res >= 0) return;

        rumbleSent = ~0u;
        RumbleFailed(res);
        rumbleBusy = false;
    }
}

void GcRumble(int port, bool on) {
    if (on) rumbleWanted |= 1u << port;
    else    rumbleWanted &= ~(1u << port);
    SendRumble();
}

void GcRumbleOff() {
    rumbleWanted = 0;
    SendRumble();
}

static void HandleReport(const uint8_t *report, uint32_t size) {
    GcPad now[4];
    if (!GcParse(report, size, now)) {
        if (lastOddSize == 0 && size > 0) {
            Log("unexpected report, first byte %02X, %d bytes", report[0], size);
            lastOddSize = std::min(size, BUFFER_SIZE);
            memcpy(lastOddReport, report, lastOddSize);
        }
        return;
    }

    lastReportTime = OSGetSystemTime();
    if (reportCount++ == 0) {
        firstReportTime = lastReportTime;
        memcpy(firstReport, report, GC_REPORT_SIZE);
        Log("first report received");
    }

    for (int i = 0; i < 4; ++i) {
        const uint8_t *raw = report + 1 + i * 9;
        PadSummary &s = summary[i];
        if (now[i].connected != pads[i].connected) {
            if (now[i].connected) Log("port %d: controller connected, type %02X", i + 1, raw[0]);
            else                  Log("port %d: controller gone", i + 1);
            GcRumble(i, false);

            // Like a GameCube does: the position while connecting is the middle
            uint8_t center[4];
            for (int k = 0; k < 4; ++k) {
                const int offset = raw[3 + k] - 128;
                center[k] = offset >= -MAX_CENTER_OFFSET && offset <= MAX_CENTER_OFFSET ? raw[3 + k] : 128;
            }
            sharedCenter[i] = Pack(center[0], center[1], center[2], center[3]);
        }
        sharedSticks[i]  = Pack(raw[3], raw[4], raw[5], raw[6]);
        sharedButtons[i] = now[i].connected
                         ? PAD_CONNECTED | (uint32_t) now[i].triggerL << 20 | (uint32_t) now[i].triggerR << 12 | now[i].hold
                         : 0;
        if (now[i].connected) {
            const uint16_t pressed = now[i].hold & ~pads[i].hold;
            if (pressed) Log(nullptr, i + 1, pressed);
            s.type = raw[0];
            s.pressed |= pressed;
            for (int k = 0; k < 6; ++k) {
                const uint8_t v = raw[3 + k];
                if (!s.seen) s.rest[k] = s.low[k] = s.high[k] = v;
                s.low[k]  = std::min(s.low[k], v);
                s.high[k] = std::max(s.high[k], v);
            }
            s.seen = true;
        }
        pads[i] = now[i];
    }
}

static void ConvertStick(uint8_t x, uint8_t y, uint8_t centerX, uint8_t centerY, float range, float &outX, float &outY) {
    const float dx = (float) (x - centerX), dy = (float) (y - centerY);
    const float distance = sqrtf(dx * dx + dy * dy);
    if (distance <= STICK_DEAD_ZONE) {
        outX = outY = 0.0f;
        return;
    }
    const float strength = std::min((distance - STICK_DEAD_ZONE) / (range - STICK_DEAD_ZONE), 1.0f);
    outX = dx / distance * strength;
    outY = dy / distance * strength;
}

bool GcRead(int port, GcInput &input) {
    const uint32_t buttons = sharedButtons[port];
    if (!(buttons & PAD_CONNECTED)) return false;

    uint32_t hold = buttons & 0x0FFF;
    if ((buttons >> 20 & 0xFF) >= TRIGGER_PRESSED) hold |= GC_L;
    if ((buttons >> 12 & 0xFF) >= TRIGGER_PRESSED) hold |= GC_R;

    // Combinations replace the buttons they are made of
    constexpr uint32_t home = GC_L | GC_R | GC_START, minus = GC_Z | GC_START;
    if ((hold & home) == home)        hold = (hold & ~home) | GC_L_R_START;
    else if ((hold & minus) == minus) hold = (hold & ~minus) | GC_Z_START;
    input.hold = hold;

    const uint32_t s = sharedSticks[port], c = sharedCenter[port];
    ConvertStick(s >> 24, s >> 16, c >> 24, c >> 16, STICK_RANGE,   input.lx, input.ly);
    ConvertStick(s >> 8,  s,       c >> 8,  c,       C_STICK_RANGE, input.cx, input.cy);
    return true;
}

uint32_t GcReportCount() {
    return reportCount;
}

static void ReadDone(uint32_t handle, int32_t error, uint8_t *buffer, uint32_t size, void *context);

static void ReadNext(uint32_t handle, void *context) {
    const int32_t res = HIDRead(handle, rxBuffer, rxSize, ReadDone, context);
    if (res < 0) {
        Log("read could not start: %d", res);
        gaveUp = true;
        ForgetPads();
    }
}

static void ReadDone(uint32_t handle, int32_t error, uint8_t *buffer, uint32_t size, void *context) {
    if (!IsCurrent(handle, context)) return;
    if (error == 0 && buffer) {
        errorsInARow = 0;
        HandleReport(buffer, size);
    } else {
        ++errorCount;
        if (error != lastError) Log("read error %d", error);
        lastError = error;
        if (++errorsInARow >= MAX_ERRORS_IN_A_ROW) {
            Log("gave up reading after %d errors in a row", errorsInARow);
            gaveUp = true;
            ForgetPads();
            return;
        }
    }
    ReadNext(handle, context);
}

static void StartCommandDone(uint32_t handle, int32_t error, uint8_t *, uint32_t size, void *context) {
    if (!IsCurrent(handle, context)) return;
    Log("start command sent: error %d, %d bytes", error, size);
    ReadNext(handle, context);      // try it anyway
}

static void SendStartCommand(uint32_t handle, void *context) {
    txBuffer[0] = COMMAND_START;
    DCFlushRange(txBuffer, BUFFER_SIZE);
    const int32_t res = HIDWrite(handle, txBuffer, 1, StartCommandDone, context);
    if (res < 0) {
        Log("start command could not be sent: %d", res);
        ReadNext(handle, context);
    }
}

static void ProtocolDone(uint32_t handle, int32_t error, uint8_t *, uint32_t, void *context) {
    if (!IsCurrent(handle, context)) return;
    Log("protocol set: error %d", error);
    SendStartCommand(handle, context);
}

static int32_t DeviceChanged(HIDClient *, HIDDevice *device, HIDAttachEvent event) {
    // The Wii U passes the IDs on in USB byte order, so 057E:0337 arrives as 7E05:3703
    const uint16_t vid = __builtin_bswap16(device->vid);
    const uint16_t pid = __builtin_bswap16(device->pid);
    const bool isAdapter = vid == ADAPTER_VID && pid == ADAPTER_PID;

    if (event != HID_DEVICE_ATTACH) {
        if (attached && device->handle == adapterHandle) {
            attached = false;
            ForgetPads();
            Log("adapter unplugged");
        }
        return HID_DEVICE_DETACH;
    }

    Log("USB device %04X:%04X, interface %d, protocol %d", vid, pid, device->interfaceIndex, device->protocol);
    Log("  packet sizes: in %d, out %d", device->maxPacketSizeRx, device->maxPacketSizeTx);
    if (!isAdapter) {
        ++otherDevices;
        return HID_DEVICE_DETACH;       // not ours, leave it to others
    }
    if (attached) {
        Log("second adapter ignored");
        return HID_DEVICE_DETACH;
    }

    adapterHandle = device->handle;
    rxSize = std::clamp<uint32_t>(device->maxPacketSizeRx, GC_REPORT_SIZE, BUFFER_SIZE);
    errorsInARow = 0;
    lastError = 0;
    gaveUp = false;
    rumbleWanted = rumbleSent = 0;
    rumbleErrorsInARow = 0;
    rumbleBusy = false;
    attached = true;

    // Some third-party adapters stay silent without this. Others may refuse it, which is fine.
    void *context = (void *) (uintptr_t) session.load();
    const int32_t res = HIDSetProtocol(device->handle, device->interfaceIndex, 1, ProtocolDone, context);
    if (res < 0) {
        Log("protocol could not be set: %d", res);
        SendStartCommand(device->handle, context);
    }
    return HID_DEVICE_ATTACH;
}

void GcNote(const char *text) {
    Log(text);
}

void GcReset() {
    ++session;
    running = false;        // the previous game took the USB library with it
    startError = 0;
    attached = gaveUp = false;
    adapterHandle = reportCount = errorCount = otherDevices = 0;
    rumbleWanted = rumbleSent = rumbleCommands = rumbleErrors = 0;
    rumbleErrorsInARow = 0;
    rumbleBusy = false;
    lastOddSize = 0;
    ForgetPads();
    memset(summary, 0, sizeof(summary));
    entryCount = 0;
    resetTime = OSGetSystemTime();
}

void GcStart() {
    if (running) return;
    if (!txBuffer) txBuffer = (uint8_t *) memalign(0x40, BUFFER_SIZE);
    if (!rxBuffer) rxBuffer = (uint8_t *) memalign(0x40, BUFFER_SIZE);
    if (!rumbleBuffer) rumbleBuffer = (uint8_t *) memalign(0x40, BUFFER_SIZE);     // works without it
    if (!txBuffer || !rxBuffer) {
        startError = -1;
        GcNote("out of memory");
        return;
    }

    const int32_t setup = HIDSetup();
    Log("USB library setup: %d", setup);
    ++session;
    memset(&client, 0, sizeof(client));
    startError = HIDAddClient(&client, DeviceChanged);
    Log("listening for USB devices: %d", startError);
    if (startError > 0) startError = 0;
    running = startError == 0;
}

void GcStop() {
    if (!running) return;

    // The motors would keep going otherwise
    GcRumbleOff();
    for (int ms = 0; ms < RUMBLE_STOP_MS && attached && rumbleBusy; ms += 5) OSSleepTicks(OSMillisecondsToTicks(5));

    running = false;
    ++session;
    attached = false;
    ForgetPads();
    Log("stopped: %d", HIDDelClient(&client));
}

std::string GcStatus() {
    if (startError < 0) return "GC adapter: USB error " + std::to_string(startError);
    if (!running)       return "GC adapter: not running";
    if (!attached) {
        if (otherDevices > 0) return "GC adapter: not found, but another USB device was";
        return "GC adapter: not found";
    }
    if (gaveUp)           return "GC adapter: found, but reading fails (" + std::to_string(lastError) + ")";
    if (reportCount == 0) return "GC adapter: found, but no data yet";

    std::string ports;
    for (int i = 0; i < 4; ++i) {
        if (pads[i].connected) ports += " " + std::to_string(i + 1);
    }
    if (ports.empty()) return "GC adapter: works, no controller plugged in";
    return "GC adapter: works, controller in port" + ports;
}

static std::string ButtonNames(uint16_t buttons) {
    static const char *const names[] = {"A", "B", "X", "Y", "Left", "Right", "Down", "Up", "Start", "Z", "R", "L"};
    std::string text;
    for (size_t i = 0; i < std::size(names); ++i) {
        if (buttons & (1 << i)) text += std::string(text.empty() ? "" : " + ") + names[i];
    }
    return text.empty() ? "none" : text;
}

static void WriteBytes(FILE *file, const char *title, const uint8_t *data, uint32_t size) {
    fprintf(file, "%s:", title);
    for (uint32_t i = 0; i < size; ++i) fprintf(file, " %02X", data[i]);
    fprintf(file, "\n");
}

bool GcSaveLog(const char *path, uint32_t titleId, const std::string &extra) {
    FILE *file = fopen(path, "w");
    if (!file) return false;

    fprintf(file, "GameCube adapter log, game %08X\n%s\n", (unsigned) titleId, GcStatus().c_str());
    const uint32_t reports = reportCount;
    const int ms = reports > 1 ? (int) OSTicksToMilliseconds(lastReportTime - firstReportTime) : 0;
    fprintf(file, "reports: %u (%u per second), read errors: %u\n", (unsigned) reports,
            ms > 0 ? (unsigned) ((uint64_t) reports * 1000 / ms) : 0, (unsigned) errorCount);
    fprintf(file, "rumble commands: %u, errors: %u\n", (unsigned) rumbleCommands, (unsigned) rumbleErrors);
    fprintf(file, "%s\n", extra.c_str());
    if (reports > 0)     WriteBytes(file, "first report", firstReport, GC_REPORT_SIZE);
    if (lastOddSize > 0) WriteBytes(file, "unexpected report", lastOddReport, lastOddSize);

    static const char *const axes[] = {"stick X", "stick Y", "C-stick X", "C-stick Y", "L", "R"};
    for (int i = 0; i < 4; ++i) {
        const PadSummary &s = summary[i];
        if (!s.seen) continue;
        fprintf(file, "\nport %d, type %02X\n  pressed so far: %s\n", i + 1, s.type, ButtonNames(s.pressed).c_str());
        for (int k = 0; k < 6; ++k) {
            fprintf(file, "  %s: start %d, lowest %d, highest %d\n", axes[k], s.rest[k], s.low[k], s.high[k]);
        }
    }

    fprintf(file, "\n");
    const uint32_t count = std::min<uint32_t>(entryCount, std::size(entries));
    for (uint32_t i = 0; i < count; ++i) {
        const LogEntry &e = entries[i];
        const int t = (int) OSTicksToMilliseconds(e.time - resetTime);
        fprintf(file, "%d.%03d s  ", t / 1000, t % 1000);
        if (e.format) fprintf(file, e.format, e.a, e.b, e.c, e.d);
        else          fprintf(file, "port %d: %s", e.a, ButtonNames(e.b).c_str());
        fprintf(file, "\n");
    }
    if (entryCount > count) fprintf(file, "(log full, %u more lines left out)\n", (unsigned) (entryCount - count));
    fclose(file);
    return true;
}
