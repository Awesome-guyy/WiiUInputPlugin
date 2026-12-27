#include "layout.h"
#include "gcadapter.h"

#include <padscore/wpad.h>
#include <vpad/input.h>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <strings.h>

struct Button {
    const char *name;
    uint32_t bit;
};

// ---- Names allowed on the right of the "=" ----

// The remote is held sideways, so its D-pad is rotated.
// UP here means "up" as the player sees it, which is RIGHT on the remote itself.
static constexpr Button kRemoteButtons[] = {
    {"UP",    WPAD_BUTTON_RIGHT},
    {"DOWN",  WPAD_BUTTON_LEFT},
    {"LEFT",  WPAD_BUTTON_UP},
    {"RIGHT", WPAD_BUTTON_DOWN},
    {"A",     WPAD_BUTTON_A},
    {"B",     WPAD_BUTTON_B},
    {"1",     WPAD_BUTTON_1},
    {"2",     WPAD_BUTTON_2},
    {"PLUS",  WPAD_BUTTON_PLUS},
    {"MINUS", WPAD_BUTTON_MINUS},
    {"SHAKE", LAYOUT_SHAKE},
    {"NONE",  0},
};

static constexpr Button kProButtons[] = {
    {"UP",    WPAD_PRO_BUTTON_UP},
    {"DOWN",  WPAD_PRO_BUTTON_DOWN},
    {"LEFT",  WPAD_PRO_BUTTON_LEFT},
    {"RIGHT", WPAD_PRO_BUTTON_RIGHT},
    {"A",     WPAD_PRO_BUTTON_A},
    {"B",     WPAD_PRO_BUTTON_B},
    {"X",     WPAD_PRO_BUTTON_X},
    {"Y",     WPAD_PRO_BUTTON_Y},
    {"L",     WPAD_PRO_BUTTON_L},
    {"R",     WPAD_PRO_BUTTON_R},
    {"ZL",    WPAD_PRO_BUTTON_ZL},
    {"ZR",    WPAD_PRO_BUTTON_ZR},
    {"L3",    WPAD_PRO_BUTTON_STICK_L},
    {"R3",    WPAD_PRO_BUTTON_STICK_R},
    {"PLUS",  WPAD_PRO_BUTTON_PLUS},
    {"MINUS", WPAD_PRO_BUTTON_MINUS},
    {"NONE",  0},
};

static constexpr Button kClassicButtons[] = {
    {"UP",    WPAD_CLASSIC_BUTTON_UP},
    {"DOWN",  WPAD_CLASSIC_BUTTON_DOWN},
    {"LEFT",  WPAD_CLASSIC_BUTTON_LEFT},
    {"RIGHT", WPAD_CLASSIC_BUTTON_RIGHT},
    {"A",     WPAD_CLASSIC_BUTTON_A},
    {"B",     WPAD_CLASSIC_BUTTON_B},
    {"X",     WPAD_CLASSIC_BUTTON_X},
    {"Y",     WPAD_CLASSIC_BUTTON_Y},
    {"L",     WPAD_CLASSIC_BUTTON_L},
    {"R",     WPAD_CLASSIC_BUTTON_R},
    {"ZL",    WPAD_CLASSIC_BUTTON_ZL},
    {"ZR",    WPAD_CLASSIC_BUTTON_ZR},
    {"PLUS",  WPAD_CLASSIC_BUTTON_PLUS},
    {"MINUS", WPAD_CLASSIC_BUTTON_MINUS},
    {"NONE",  0},
};

static constexpr Button kGamepadButtons[] = {
    {"UP",    VPAD_BUTTON_UP},
    {"DOWN",  VPAD_BUTTON_DOWN},
    {"LEFT",  VPAD_BUTTON_LEFT},
    {"RIGHT", VPAD_BUTTON_RIGHT},
    {"A",     VPAD_BUTTON_A},
    {"B",     VPAD_BUTTON_B},
    {"X",     VPAD_BUTTON_X},
    {"Y",     VPAD_BUTTON_Y},
    {"L",     VPAD_BUTTON_L},
    {"R",     VPAD_BUTTON_R},
    {"ZL",    VPAD_BUTTON_ZL},
    {"ZR",    VPAD_BUTTON_ZR},
    {"L3",    VPAD_BUTTON_STICK_L},
    {"R3",    VPAD_BUTTON_STICK_R},
    {"PLUS",  VPAD_BUTTON_PLUS},
    {"MINUS", VPAD_BUTTON_MINUS},
    {"NONE",  0},
};

// ---- Built-in layouts ----

struct Mapping {
    const char *name; // name on the left of the "="
    uint32_t from;    // bit on the real controller
    uint32_t to;      // bit the game sees
};

static constexpr Mapping kClassicSideways[] = {
    {"UP",    WPAD_CLASSIC_BUTTON_UP,    WPAD_BUTTON_RIGHT},
    {"DOWN",  WPAD_CLASSIC_BUTTON_DOWN,  WPAD_BUTTON_LEFT},
    {"LEFT",  WPAD_CLASSIC_BUTTON_LEFT,  WPAD_BUTTON_UP},
    {"RIGHT", WPAD_CLASSIC_BUTTON_RIGHT, WPAD_BUTTON_DOWN},
    {"A",     WPAD_CLASSIC_BUTTON_A,     WPAD_BUTTON_2},
    {"B",     WPAD_CLASSIC_BUTTON_B,     WPAD_BUTTON_1},
    {"X",     WPAD_CLASSIC_BUTTON_X,     WPAD_BUTTON_A},
    {"Y",     WPAD_CLASSIC_BUTTON_Y,     WPAD_BUTTON_B},
    {"L",     WPAD_CLASSIC_BUTTON_L,     0},
    {"R",     WPAD_CLASSIC_BUTTON_R,     0},
    {"ZL",    WPAD_CLASSIC_BUTTON_ZL,    0},
    {"ZR",    WPAD_CLASSIC_BUTTON_ZR,    0},
    {"PLUS",  WPAD_CLASSIC_BUTTON_PLUS,  WPAD_BUTTON_PLUS},
    {"MINUS", WPAD_CLASSIC_BUTTON_MINUS, WPAD_BUTTON_MINUS},
};

static constexpr Mapping kNunchukSideways[] = {
    {"UP",    WPAD_BUTTON_UP,    0},
    {"DOWN",  WPAD_BUTTON_DOWN,  0},
    {"LEFT",  WPAD_BUTTON_LEFT,  0},
    {"RIGHT", WPAD_BUTTON_RIGHT, 0},
    {"A",     WPAD_BUTTON_A,     WPAD_BUTTON_2},
    {"B",     WPAD_BUTTON_B,     WPAD_BUTTON_1},
    {"1",     WPAD_BUTTON_1,     0},
    {"2",     WPAD_BUTTON_2,     0},
    {"C",     WPAD_BUTTON_C,     WPAD_BUTTON_A},
    {"Z",     WPAD_BUTTON_Z,     WPAD_BUTTON_B},
    {"PLUS",  WPAD_BUTTON_PLUS,  WPAD_BUTTON_PLUS},
    {"MINUS", WPAD_BUTTON_MINUS, WPAD_BUTTON_MINUS},
};

static constexpr Mapping kClassicPro[] = {
    {"UP",    WPAD_CLASSIC_BUTTON_UP,    WPAD_PRO_BUTTON_UP},
    {"DOWN",  WPAD_CLASSIC_BUTTON_DOWN,  WPAD_PRO_BUTTON_DOWN},
    {"LEFT",  WPAD_CLASSIC_BUTTON_LEFT,  WPAD_PRO_BUTTON_LEFT},
    {"RIGHT", WPAD_CLASSIC_BUTTON_RIGHT, WPAD_PRO_BUTTON_RIGHT},
    {"A",     WPAD_CLASSIC_BUTTON_A,     WPAD_PRO_BUTTON_A},
    {"B",     WPAD_CLASSIC_BUTTON_B,     WPAD_PRO_BUTTON_B},
    {"X",     WPAD_CLASSIC_BUTTON_X,     WPAD_PRO_BUTTON_X},
    {"Y",     WPAD_CLASSIC_BUTTON_Y,     WPAD_PRO_BUTTON_Y},
    {"L",     WPAD_CLASSIC_BUTTON_L,     WPAD_PRO_BUTTON_L},
    {"R",     WPAD_CLASSIC_BUTTON_R,     WPAD_PRO_BUTTON_R},
    {"ZL",    WPAD_CLASSIC_BUTTON_ZL,    WPAD_PRO_BUTTON_ZL},
    {"ZR",    WPAD_CLASSIC_BUTTON_ZR,    WPAD_PRO_BUTTON_ZR},
    {"PLUS",  WPAD_CLASSIC_BUTTON_PLUS,  WPAD_PRO_BUTTON_PLUS},
    {"MINUS", WPAD_CLASSIC_BUTTON_MINUS, WPAD_PRO_BUTTON_MINUS},
};

static constexpr Mapping kNunchukPro[] = {
    {"UP",    WPAD_BUTTON_UP,    WPAD_PRO_BUTTON_UP},
    {"DOWN",  WPAD_BUTTON_DOWN,  WPAD_PRO_BUTTON_DOWN},
    {"LEFT",  WPAD_BUTTON_LEFT,  WPAD_PRO_BUTTON_LEFT},
    {"RIGHT", WPAD_BUTTON_RIGHT, WPAD_PRO_BUTTON_RIGHT},
    {"A",     WPAD_BUTTON_A,     WPAD_PRO_BUTTON_A},
    {"B",     WPAD_BUTTON_B,     WPAD_PRO_BUTTON_B},
    {"1",     WPAD_BUTTON_1,     WPAD_PRO_BUTTON_X},
    {"2",     WPAD_BUTTON_2,     WPAD_PRO_BUTTON_Y},
    {"C",     WPAD_BUTTON_C,     WPAD_PRO_BUTTON_L},
    {"Z",     WPAD_BUTTON_Z,     WPAD_PRO_BUTTON_ZL},
    {"PLUS",  WPAD_BUTTON_PLUS,  WPAD_PRO_BUTTON_PLUS},
    {"MINUS", WPAD_BUTTON_MINUS, WPAD_PRO_BUTTON_MINUS},
};

static constexpr Mapping kGamepadSideways[] = {
    {"UP",    VPAD_BUTTON_UP,      WPAD_BUTTON_RIGHT},
    {"DOWN",  VPAD_BUTTON_DOWN,    WPAD_BUTTON_LEFT},
    {"LEFT",  VPAD_BUTTON_LEFT,    WPAD_BUTTON_UP},
    {"RIGHT", VPAD_BUTTON_RIGHT,   WPAD_BUTTON_DOWN},
    {"A",     VPAD_BUTTON_A,       WPAD_BUTTON_2},
    {"B",     VPAD_BUTTON_B,       WPAD_BUTTON_1},
    {"X",     VPAD_BUTTON_X,       WPAD_BUTTON_A},
    {"Y",     VPAD_BUTTON_Y,       WPAD_BUTTON_B},
    {"L",     VPAD_BUTTON_L,       0},
    {"R",     VPAD_BUTTON_R,       0},
    {"ZL",    VPAD_BUTTON_ZL,      0},
    {"ZR",    VPAD_BUTTON_ZR,      0},
    {"L3",    VPAD_BUTTON_STICK_L, 0},
    {"R3",    VPAD_BUTTON_STICK_R, 0},
    {"PLUS",  VPAD_BUTTON_PLUS,    WPAD_BUTTON_PLUS},
    {"MINUS", VPAD_BUTTON_MINUS,   WPAD_BUTTON_MINUS},
};

static constexpr Mapping kGamepadPro[] = {
    {"UP",    VPAD_BUTTON_UP,      WPAD_PRO_BUTTON_UP},
    {"DOWN",  VPAD_BUTTON_DOWN,    WPAD_PRO_BUTTON_DOWN},
    {"LEFT",  VPAD_BUTTON_LEFT,    WPAD_PRO_BUTTON_LEFT},
    {"RIGHT", VPAD_BUTTON_RIGHT,   WPAD_PRO_BUTTON_RIGHT},
    {"A",     VPAD_BUTTON_A,       WPAD_PRO_BUTTON_A},
    {"B",     VPAD_BUTTON_B,       WPAD_PRO_BUTTON_B},
    {"X",     VPAD_BUTTON_X,       WPAD_PRO_BUTTON_X},
    {"Y",     VPAD_BUTTON_Y,       WPAD_PRO_BUTTON_Y},
    {"L",     VPAD_BUTTON_L,       WPAD_PRO_BUTTON_L},
    {"R",     VPAD_BUTTON_R,       WPAD_PRO_BUTTON_R},
    {"ZL",    VPAD_BUTTON_ZL,      WPAD_PRO_BUTTON_ZL},
    {"ZR",    VPAD_BUTTON_ZR,      WPAD_PRO_BUTTON_ZR},
    {"L3",    VPAD_BUTTON_STICK_L, WPAD_PRO_BUTTON_STICK_L},
    {"R3",    VPAD_BUTTON_STICK_R, WPAD_PRO_BUTTON_STICK_R},
    {"PLUS",  VPAD_BUTTON_PLUS,    WPAD_PRO_BUTTON_PLUS},
    {"MINUS", VPAD_BUTTON_MINUS,   WPAD_PRO_BUTTON_MINUS},
};

static constexpr Mapping kGamepadClassic[] = {
    {"UP",    VPAD_BUTTON_UP,      WPAD_CLASSIC_BUTTON_UP},
    {"DOWN",  VPAD_BUTTON_DOWN,    WPAD_CLASSIC_BUTTON_DOWN},
    {"LEFT",  VPAD_BUTTON_LEFT,    WPAD_CLASSIC_BUTTON_LEFT},
    {"RIGHT", VPAD_BUTTON_RIGHT,   WPAD_CLASSIC_BUTTON_RIGHT},
    {"A",     VPAD_BUTTON_A,       WPAD_CLASSIC_BUTTON_A},
    {"B",     VPAD_BUTTON_B,       WPAD_CLASSIC_BUTTON_B},
    {"X",     VPAD_BUTTON_X,       WPAD_CLASSIC_BUTTON_X},
    {"Y",     VPAD_BUTTON_Y,       WPAD_CLASSIC_BUTTON_Y},
    {"L",     VPAD_BUTTON_L,       WPAD_CLASSIC_BUTTON_L},
    {"R",     VPAD_BUTTON_R,       WPAD_CLASSIC_BUTTON_R},
    {"ZL",    VPAD_BUTTON_ZL,      WPAD_CLASSIC_BUTTON_ZL},
    {"ZR",    VPAD_BUTTON_ZR,      WPAD_CLASSIC_BUTTON_ZR},
    {"L3",    VPAD_BUTTON_STICK_L, 0},
    {"R3",    VPAD_BUTTON_STICK_R, 0},
    {"PLUS",  VPAD_BUTTON_PLUS,    WPAD_CLASSIC_BUTTON_PLUS},
    {"MINUS", VPAD_BUTTON_MINUS,   WPAD_CLASSIC_BUTTON_MINUS},
};

static constexpr Mapping kProGamepad[] = {
    {"UP",    WPAD_PRO_BUTTON_UP,      VPAD_BUTTON_UP},
    {"DOWN",  WPAD_PRO_BUTTON_DOWN,    VPAD_BUTTON_DOWN},
    {"LEFT",  WPAD_PRO_BUTTON_LEFT,    VPAD_BUTTON_LEFT},
    {"RIGHT", WPAD_PRO_BUTTON_RIGHT,   VPAD_BUTTON_RIGHT},
    {"A",     WPAD_PRO_BUTTON_A,       VPAD_BUTTON_A},
    {"B",     WPAD_PRO_BUTTON_B,       VPAD_BUTTON_B},
    {"X",     WPAD_PRO_BUTTON_X,       VPAD_BUTTON_X},
    {"Y",     WPAD_PRO_BUTTON_Y,       VPAD_BUTTON_Y},
    {"L",     WPAD_PRO_BUTTON_L,       VPAD_BUTTON_L},
    {"R",     WPAD_PRO_BUTTON_R,       VPAD_BUTTON_R},
    {"ZL",    WPAD_PRO_BUTTON_ZL,      VPAD_BUTTON_ZL},
    {"ZR",    WPAD_PRO_BUTTON_ZR,      VPAD_BUTTON_ZR},
    {"L3",    WPAD_PRO_BUTTON_STICK_L, VPAD_BUTTON_STICK_L},
    {"R3",    WPAD_PRO_BUTTON_STICK_R, VPAD_BUTTON_STICK_R},
    {"PLUS",  WPAD_PRO_BUTTON_PLUS,    VPAD_BUTTON_PLUS},
    {"MINUS", WPAD_PRO_BUTTON_MINUS,   VPAD_BUTTON_MINUS},
};

static constexpr Mapping kNunchukGamepad[] = {
    {"UP",    WPAD_BUTTON_UP,    VPAD_BUTTON_UP},
    {"DOWN",  WPAD_BUTTON_DOWN,  VPAD_BUTTON_DOWN},
    {"LEFT",  WPAD_BUTTON_LEFT,  VPAD_BUTTON_LEFT},
    {"RIGHT", WPAD_BUTTON_RIGHT, VPAD_BUTTON_RIGHT},
    {"A",     WPAD_BUTTON_A,     VPAD_BUTTON_A},
    {"B",     WPAD_BUTTON_B,     VPAD_BUTTON_B},
    {"1",     WPAD_BUTTON_1,     VPAD_BUTTON_X},
    {"2",     WPAD_BUTTON_2,     VPAD_BUTTON_Y},
    {"C",     WPAD_BUTTON_C,     VPAD_BUTTON_L},
    {"Z",     WPAD_BUTTON_Z,     VPAD_BUTTON_ZL},
    {"PLUS",  WPAD_BUTTON_PLUS,  VPAD_BUTTON_PLUS},
    {"MINUS", WPAD_BUTTON_MINUS, VPAD_BUTTON_MINUS},
};

static constexpr Mapping kGamecubeSideways[] = {
    {"UP",       GC_UP,       WPAD_BUTTON_RIGHT},
    {"DOWN",     GC_DOWN,     WPAD_BUTTON_LEFT},
    {"LEFT",     GC_LEFT,     WPAD_BUTTON_UP},
    {"RIGHT",    GC_RIGHT,    WPAD_BUTTON_DOWN},
    {"A",        GC_A,        WPAD_BUTTON_2},
    {"B",        GC_B,        WPAD_BUTTON_1},
    {"X",        GC_X,        WPAD_BUTTON_A},
    {"Y",        GC_Y,        WPAD_BUTTON_B},
    {"L",        GC_L,        0},
    {"R",        GC_R,        LAYOUT_SHAKE},
    {"Z",        GC_Z,        0},
    {"START",    GC_START,    WPAD_BUTTON_PLUS},
    {"Z+START",  GC_Z_START,  WPAD_BUTTON_MINUS},
};

static constexpr Mapping kGamecubePro[] = {
    {"UP",       GC_UP,       WPAD_PRO_BUTTON_UP},
    {"DOWN",     GC_DOWN,     WPAD_PRO_BUTTON_DOWN},
    {"LEFT",     GC_LEFT,     WPAD_PRO_BUTTON_LEFT},
    {"RIGHT",    GC_RIGHT,    WPAD_PRO_BUTTON_RIGHT},
    {"A",        GC_A,        WPAD_PRO_BUTTON_A},
    {"B",        GC_B,        WPAD_PRO_BUTTON_B},
    {"X",        GC_X,        WPAD_PRO_BUTTON_X},
    {"Y",        GC_Y,        WPAD_PRO_BUTTON_Y},
    {"L",        GC_L,        WPAD_PRO_BUTTON_ZL},
    {"R",        GC_R,        WPAD_PRO_BUTTON_ZR},
    {"Z",        GC_Z,        WPAD_PRO_BUTTON_R},
    {"START",    GC_START,    WPAD_PRO_BUTTON_PLUS},
    {"Z+START",  GC_Z_START,  WPAD_PRO_BUTTON_MINUS},
};

constexpr int MAX_MAPPINGS = 16;

struct Section {
    const char *name;
    const Mapping *mappings;
    int mappingCount;
    const Button *targets;
    int targetCount;
};

template<int M, int T>
static constexpr Section MakeSection(const char *name, const Mapping (&mappings)[M], const Button (&targets)[T]) {
    static_assert(M <= MAX_MAPPINGS);
    return {name, mappings, M, targets, T};
}

// Same order as LayoutSection
static constexpr Section kSections[] = {
    MakeSection("classic_sideways", kClassicSideways, kRemoteButtons),
    MakeSection("nunchuk_sideways", kNunchukSideways, kRemoteButtons),
    MakeSection("classic_pro",      kClassicPro,      kProButtons),
    MakeSection("nunchuk_pro",      kNunchukPro,      kProButtons),
    MakeSection("gamepad_sideways", kGamepadSideways, kRemoteButtons),
    MakeSection("gamepad_pro",      kGamepadPro,      kProButtons),
    MakeSection("gamepad_classic",  kGamepadClassic,  kClassicButtons),
    MakeSection("pro_gamepad",      kProGamepad,      kGamepadButtons),
    MakeSection("nunchuk_gamepad",  kNunchukGamepad,  kGamepadButtons),
    MakeSection("gamecube_sideways", kGamecubeSideways, kRemoteButtons),
    MakeSection("gamecube_pro",      kGamecubePro,      kProButtons),
};
static_assert(std::size(kSections) == LAYOUT_SECTION_COUNT);

// The layout in use: what each entry of kSections[section].mappings currently turns into
static uint32_t activeTargets[LAYOUT_SECTION_COUNT][MAX_MAPPINGS];

// ---- File parsing ----

// Removes spaces from both ends, in place
static char *Trim(char *s) {
    while (isspace((unsigned char) *s)) ++s;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char) end[-1])) --end;
    *end = '\0';
    return s;
}

static int FindSection(const char *name) {
    for (int i = 0; i < LAYOUT_SECTION_COUNT; ++i) {
        if (strcasecmp(kSections[i].name, name) == 0) return i;
    }
    return -1;
}

// Handles one line. Returns false if it has a mistake.
static bool ParseLine(char *line, int &section) {
    line[strcspn(line, ";#")] = '\0'; // comments
    line = Trim(line);
    if (*line == '\0') return true;

    if (*line == '[') {
        char *close = strchr(line, ']');
        if (!close || close[1] != '\0') {
            section = -1;
            return false;
        }
        *close = '\0';
        section = FindSection(Trim(line + 1));
        return section >= 0;
    }

    char *equals = strchr(line, '=');
    if (!equals || section < 0) return false;
    *equals = '\0';
    const char *from = Trim(line);
    const char *to   = Trim(equals + 1);

    const Section &s = kSections[section];
    for (int m = 0; m < s.mappingCount; ++m) {
        if (strcasecmp(s.mappings[m].name, from) != 0) continue;
        for (int t = 0; t < s.targetCount; ++t) {
            if (strcasecmp(s.targets[t].name, to) != 0) continue;
            activeTargets[section][m] = s.targets[t].bit;
            return true;
        }
        return false;
    }
    return false;
}

// ---- Public functions ----

void LayoutReset() {
    for (int i = 0; i < LAYOUT_SECTION_COUNT; ++i) {
        for (int m = 0; m < kSections[i].mappingCount; ++m) {
            activeTargets[i][m] = kSections[i].mappings[m].to;
        }
    }
}

int LayoutLoad(const char *path) {
    LayoutReset();

    FILE *file = fopen(path, "r");
    if (!file) return LAYOUT_NOT_FOUND;

    int mistakes = 0;
    int section = -1;
    bool firstLine = true;
    char buffer[256];
    while (fgets(buffer, sizeof(buffer), file)) {
        // Line longer than the buffer (only a long comment should be): drop the rest of it
        if (!strchr(buffer, '\n')) {
            int c;
            while ((c = fgetc(file)) != EOF && c != '\n') {}
        }

        char *line = buffer;
        // Some Windows editors put an invisible marker at the start of the file
        if (firstLine && strncmp(line, "\xEF\xBB\xBF", 3) == 0) line += 3;
        firstLine = false;

        if (!ParseLine(line, section)) ++mistakes;
    }
    fclose(file);
    return mistakes;
}

uint32_t LayoutConvert(LayoutSection section, uint32_t held) {
    const Section &s = kSections[section];
    uint32_t out = 0;
    for (int m = 0; m < s.mappingCount; ++m) {
        if (held & s.mappings[m].from) out |= activeTargets[section][m];
    }
    return out;
}
