// SPDX-License-Identifier: GPL-2.0-or-later
// Training only. Emit only candidate windows with the input block number.
#include "features.hpp"
extern "C" __declspec(dllexport)
int extract(const float *samples, int blocks, float *output) {
    typing::Activity extractor;
    typing::Activity::Row row{};
    int count = 0;
    for (int i=0; i<blocks; ++i) {
        const float *planes[]{samples+i*480};
        if (!extractor.feed(planes, 1, row)) continue;
        *output++ = float(i);
        for (float x : row) *output++ = x;
        ++count;
    }
    return count;
}
