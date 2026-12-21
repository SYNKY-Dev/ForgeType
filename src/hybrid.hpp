// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

namespace typing {
// Offsets in the current *output* packet. Equal offsets represent a chord.
// Non-null, even if empty, means the session has a live direct connection.
struct PressBlock {
    static constexpr unsigned capacity=128;
    unsigned size=0;
    unsigned offset[capacity];
};

class Hybrid {
    int since = 100, pending = 100, previous = 0, hold = 0;
    bool pendingAI = false;
public:
    bool matchedNow = false;
    // The audio front end reports a transient two 10 ms blocks late.
    // Relative to a keyboard notification, accept audio at [-50,+100] ms.
    bool step(bool pulse, bool candidate, bool classified, bool sharp=false) {
        if (previous) --previous;
        if (hold) --hold;
        if (since <= 12) ++since;
        if (pending <= 3) ++pending;
        if (pulse) since = 0;
        // A single coincident, sharp impact may deepen an existing cut
        // in the delayed audio path. It cannot start a burst by itself.
        matchedNow = sharp && since <= 12;
        if (candidate) {
            pending = 0;
            pendingAI = classified;
        }
        if (pending <= 3 && since <= 12) {
            // Spend each notification and each acoustic candidate at most once.
            matchedNow |= pending == 0;
            if (previous || pendingAI) hold = 48;
            previous = 40;
            pending = since = 100;
        }
        return hold != 0;
    }
};
} // namespace typing
