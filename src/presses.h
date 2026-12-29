#pragma once
// Works out what "held before" is for each sample of one read, so that new presses end up where games expect them.
#include <cstdint>

class Presses {
public:
    // loose: the library's default mode, in which all samples of a read have the same button data.
    // A game may then look at any of them, usually the newest.
    // tight: every sample has its own buttons, and a press is only in the sample where it happened.
    // state: what was held at the end of the last read, updated by Next.
    Presses(bool loose, uint32_t newestHold, uint32_t &state)
        : loose(loose), newestHold(newestHold), before(state), state(state) {}

    // Call for each sample, oldest to newest. May change hold, returns what was held before.
    uint32_t Next(uint32_t &hold) {
        if (loose) hold = newestHold;
        const uint32_t prev = loose ? before : state;
        state = hold;
        return prev;
    }

private:
    const bool loose;
    const uint32_t newestHold, before;
    uint32_t &state;
};
