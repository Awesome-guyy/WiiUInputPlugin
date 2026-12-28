#include "library.h"
#include <coreinit/debug.h>
#include <cstdio>
#include <cstring>

static uint32_t start, end;     // end is the first address after the library's code

// The system names an address like "padscore|KPADReadEx"
static bool IsInside(uint32_t address) {
    char name[128] = {};
    OSGetSymbolName(address, name, sizeof(name));
    return strncmp(name, "padscore|", 9) == 0;
}

// Walks from an address inside the library to the last one that still is
static uint32_t FindEdge(uint32_t inside, int direction) {
    constexpr uint32_t MAX_SIZE = 0x200000;     // the real one is much smaller
    uint32_t distance = 0;
    for (uint32_t step = 0x1000; step >= 4; step /= 2) {
        while (distance + step <= MAX_SIZE && IsInside(inside + direction * (int32_t) (distance + step))) distance += step;
    }
    return inside + direction * (int32_t) distance;
}

void LibraryFind(uint32_t insideAddress) {
    insideAddress &= ~3u;
    if (LibraryContains((const void *) (uintptr_t) insideAddress) || !IsInside(insideAddress)) return;
    const uint32_t first = FindEdge(insideAddress, -1);
    end   = FindEdge(insideAddress, 1) + 4;
    start = first;
}

void LibraryForget() {
    start = end = 0;
}

bool LibraryFound() {
    return start != 0;
}

bool LibraryContains(const void *address) {
    const uint32_t a = (uint32_t) (uintptr_t) address;
    return start != 0 && a >= start && a < end;
}

std::string LibraryRange() {
    if (!LibraryFound()) return "not found";
    char text[32];
    snprintf(text, sizeof(text), "%08X - %08X", (unsigned) start, (unsigned) end);
    return text;
}
