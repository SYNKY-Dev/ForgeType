// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <cstdint>
#include "hybrid.hpp"

namespace presence {
inline uint64_t nowNs() {
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    uint64_t t=counter.QuadPart, hz=frequency.QuadPart;
    return (t/hz)*1000000000ULL + (t%hz)*1000000000ULL/hz;
}

// Audio initially arrives on the capture timeline. The engine outputs
// buffered microphone samples from 30 ms earlier, including on 44.1 kHz.
inline uint64_t outputStart(uint64_t capture, uint64_t now, unsigned frames, unsigned rate) {
    uint64_t ns=uint64_t(frames)*1000000000/rate;
    if (!capture || capture>now+50000000 || capture+500000000<now)
        capture=now>ns ? now-ns : 0;
    return capture>30000000 ? capture-30000000 : 0;
}

// One writer (window thread), one reader (audio thread). Fixed anonymous
// storage. No event identity, heap, blocking, logs or persistent history.
// Discard may also run on a control thread. It never advances either cursor.
struct Pending {
    static constexpr unsigned count=typing::PressBlock::capacity;
    volatile LONG written, read;
    alignas(8) volatile LONG64 ns[count];
    void discard() {
        for (auto &v:ns) InterlockedExchange64(&v,0);
    }
    bool push(uint64_t stamp) {
        unsigned w=unsigned(written);
        if (w-unsigned(InterlockedCompareExchange(&read,0,0))>=count) return false;
        InterlockedExchange64(&ns[w%count],LONG64(stamp));
        InterlockedExchange(&written,LONG(w+1));
        return true;
    }
    void take(typing::PressBlock &out, uint64_t start, unsigned frames, unsigned rate) {
        out.size=0;
        unsigned r=unsigned(read), end=unsigned(InterlockedCompareExchange(&written,0,0));
        while (r!=end && out.size<count) {
            auto &cell=ns[r%count];
            uint64_t t=uint64_t(InterlockedCompareExchange64(&cell,0,0));
            if (t && t+250000000>=start && t<=start+1000000000) {
                // A late press goes on the earliest unrendered sample.
                uint64_t pos=t>start ? ((t-start)*rate+500000000)/1000000000 : 0;
                if (pos>=frames) break;
                if (InterlockedExchange64(&cell,0)) out.offset[out.size++]=unsigned(pos);
            } else if (t) InterlockedExchange64(&cell,0);
            ++r;
        }
        InterlockedExchange(&read,LONG(r));
    }
};

struct Mailbox {
    volatile LONG enabled, audio, running, heartbeat;
    Pending pending;
    void stop() {
        InterlockedExchange(&enabled,0);
        InterlockedExchange(&running,0);
        pending.discard();
    }
    bool live(DWORD now) const {
        return enabled && running && LONG(now-DWORD(heartbeat))<450;
    }
    bool sample(DWORD now, typing::PressBlock &out, uint64_t start, unsigned frames, unsigned rate) {
        out.size=0;
        if (!enabled) return false;
        InterlockedExchange(&audio,LONG(now));
        if (!live(now)) { pending.discard(); return false; }
        pending.take(out,start,frames,rate);
        return true;
    }
    void pause() {
        InterlockedExchange(&audio,LONG(GetTickCount()-1000));
        pending.discard();
    }
};

// Only called by the opt-in helper / Calls window. Windows returns a
// whole packet. Use only its type and break flag, then wipe the buffer.
inline bool isPress(DWORD type, USHORT flags) {
    return type==RIM_TYPEKEYBOARD && !(flags & RI_KEY_BREAK);
}
inline void onInput(LPARAM lp, Pending &pending) {
    uint64_t stamp=nowNs();
    RAWINPUT packet{};
    UINT bytes=sizeof(packet);
    UINT n=GetRawInputData(reinterpret_cast<HRAWINPUT>(lp),RID_INPUT,&packet,&bytes,sizeof(RAWINPUTHEADER));
    bool press=n!=UINT(-1) && n>=sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD) &&
               isPress(packet.header.dwType,packet.data.keyboard.Flags);
    SecureZeroMemory(&packet,sizeof(packet));
    if (press) pending.push(stamp);
}

inline bool subscribe(HWND target, bool on) {
    RAWINPUTDEVICE only{1,6,on ? DWORD(RIDEV_INPUTSINK) : DWORD(RIDEV_REMOVE),on ? target : nullptr};
    return RegisterRawInputDevices(&only,1,sizeof(only))!=FALSE;
}
} // namespace presence
