// The sound module: SPC700, 64 KB RAM, boot ROM, three timers, four ports, S-DSP.
// It runs in a fiber, so it can stop in the middle of an instruction: at every port
// access of the main CPU it stands at exactly the same moment as the main CPU.
#pragma once
#include "spc700.h"
#include "sdsp.h"
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace snes {
struct Apu {
    using u8 = uint8_t; using u16 = uint16_t;
    u8 ram[0x10000]; u8 in[4] = {}, out[4] = {};       // ports: in = written by the main CPU
    Spc700<Apu> cpu{*this}; Sdsp dsp{ram}; std::vector<int16_t> audio;
    int64_t clock = 0, target = 0;                      // half cycles (2.048 MHz)
    u8 bootRom[64] = {};

    Apu() { for (int i = 0; i < 0x10000; i++) ram[i] = i & 0x20 ? 0xff : 0; }
    ~Apu() { if (fiber) DeleteFiber(fiber); }
    Apu(const Apu&) = delete; Apu& operator=(const Apu&) = delete;
    void reset() {   // only while the fiber is at rest
        if (fiber) { DeleteFiber(fiber); fiber = nullptr; } resting = true;
        test = 0x0a; control = 0x80; dspAddr = 0; for (auto& t : tm) t = Timer{}; div = 0; for (int i = 0; i < 4; i++) in[i] = out[i] = 0;
        dsp.reset(); cpu.a = cpu.x = cpu.y = 0; cpu.sp = 0xef; cpu.psw = 2; cpu.stopped = false; cpu.pc = u16(rd(0xfffe) | rd(0xffff) << 8);
    }
    void runTo(int64_t t) {
        if (t <= clock) return; resting = false;
        target = t; if (!fiber) { fiber = CreateFiber(65536, entry, this); }
        home = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr); SwitchToFiber(fiber);
    }

    // For a save state the SPC700 must stand between two instructions. With hold set it stops at the next such place,
    // also before the time it was sent to, and goes on from there at the next runTo().
    bool hold = false, resting = true;
    template <class S> void state(S& s) {
        s.raw(ram, size_t(reinterpret_cast<u8*>(&cpu) - ram)); cpu.state(s); dsp.state(s); s.raw(&clock, sizeof clock); s.raw(&target, sizeof target);
        s.raw(tm, sizeof tm); s.raw(&test, 1); s.raw(&control, 1); s.raw(&dspAddr, 1); s.raw(aux, 2); s.raw(&div, 1);
        if (!s.saving) { if (fiber) { DeleteFiber(fiber); fiber = nullptr; } resting = true; }
    }

    // --- bus of the SPC700 ---
    // Everything a cycle does happens at its end, except that the ports are sampled halfway through a read.
    // (bsnes found this with Kishin Douji Zenki - Tenchi Meidou, whose start-up hangs otherwise.)
    u8 read(u16 a) {
        if ((a & 0xfffc) != 0xf4) { cycle(a, false); return rd(a); }
        const int hf = half[test >> 6]; clock += hf; sync(); const u8 v = in[a & 3]; clock -= hf; cycle(a, false); return v;
    }
    void idle() { cycle(0, true); }
    void write(u16 a, u8 v) {
        cycle(a, false); if ((test & 2) && !(test & 4)) ram[a] = v;
        if ((a & 0xfff0) != 0xf0) return;
        switch (a & 15) {
        case 0: if (!(cpu.psw & 32)) { test = v; for (auto& t : tm) line(t); } break;
        case 1:
            if (v & 0x10) in[0] = in[1] = 0; if (v & 0x20) in[2] = in[3] = 0;
            for (int i = 0; i < 3; i++) { if ((v >> i & 1) && !(control >> i & 1)) tm[i].s2 = tm[i].s3 = 0; } control = v; break;
        case 2: dspAddr = v; break; case 3: if (!(dspAddr & 0x80)) dsp.write(dspAddr, v); break;
        case 4: case 5: case 6: case 7: out[a & 3] = v; break; case 8: case 9: aux[a & 1] = v; break;
        case 10: case 11: case 12: tm[(a & 15) - 10].target = v; break; default: break;
        }
    }

private:
    struct Timer { u8 s1 = 0, ln = 0, s2 = 0, s3 = 0, target = 0; } tm[3];
    u8 test = 0x0a, control = 0x80, dspAddr = 0, aux[2] = {}; void *fiber = nullptr, *home = nullptr; u8 div = 0;
    static void CALLBACK entry(void* p) { Apu& a = *static_cast<Apu*>(p); for (;;) { a.cpu.step(); if (a.hold) { a.resting = true; SwitchToFiber(a.home); a.resting = false; } } }
    void line(Timer& t) {
        const u8 n = t.s1 && (test & 8) && !(test & 1), o = t.ln; t.ln = n; if (!(o && !n)) return;
        if (!(control >> (&t - tm) & 1)) return; if (++t.s2 != t.target) return; t.s2 = 0; t.s3 = (t.s3 + 1) & 15;
    }
    static constexpr int half[4] = {1, 2, 5, 10};
    void sync() { while (clock >= target) SwitchToFiber(home); }   // let the main CPU catch up to this moment
    void cycle(u16 a, bool idle_) {
        static constexpr u8 cw[4] = {2, 4, 10, 20}, tw[4] = {2, 4, 8, 16};
        const int w = idle_ || (a & 0xfff0) == 0xf0 || (a >= 0xffc0 && (control & 0x80)) ? test >> 6 : test >> 4 & 3;
        clock += cw[w];
        const u8 o = div; div = u8(o + tw[w]); if ((o ^ div) & 16) { if ((o ^ div) & 128) for (int i = 0; i < 2; i++) { tm[i].s1 ^= 1; line(tm[i]); } tm[2].s1 ^= 1; line(tm[2]); }   // one divider feeds all timers
        for (int i = cw[w] >> 1; i > 0; i--) if (dsp.step()) { audio.push_back(int16_t(dsp.outL)); audio.push_back(int16_t(dsp.outR)); }
        sync();
    }
    u8 rd(u16 a) {
        if (a >= 0xffc0 && (control & 0x80)) return bootRom[a & 63];
        if ((a & 0xfff0) != 0xf0) return test & 4 ? 0x5a : ram[a];
        switch (a & 15) {
        case 2: return dspAddr; case 3: return dsp.read(dspAddr); case 4: case 5: case 6: case 7: return in[a & 3]; case 8: case 9: return aux[a & 1];
        case 13: case 14: case 15: { Timer& t = tm[(a & 15) - 13]; const u8 v = t.s3; t.s3 = 0; return v; } default: return 0;
        }
    }
};
}
