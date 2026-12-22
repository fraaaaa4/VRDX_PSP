// The SH-2s' state and memory for the translated code (gen/sh2_*.c). Each CPU runs on its own stack (coroutine) with
// its own record.
#pragma once
#include "vr.h"
typedef struct SH2 {
    u32 r[16], t, pr, gbr, mach, macl, pc, sr, vbr;
    u32 ovl; // which program is in the data array (offset in SDRAM), 0: look again
    int cpu;
    u32 polls, lastpoll, fade;
    struct {
        u32 sar, dar, tcr, chcr;
    } dma[2];
    u32 dmaor;
    u32 dvsr, dvdnt, dvcr, dvh, dvl, dvh2, dvl2;
    u8 da[0x1000] __attribute__((aligned(16))); // the data array (0xc0000000)
} SH2;
extern SH2 msh2, ssh2;
struct ShFn {
    u32 off;
    void (*fn)(SH2 *);
};
struct ShOvl {
    u32 off, size;
};
extern const struct ShFn sh_table[];
extern const int sh_count;
extern const struct ShOvl sh_ovl[];
extern const int sh_novl;
void sh_call(SH2 *s, u32 addr);
void sh_poll(SH2 *s, u32 pc);
#define POLL(s, pc) sh_poll(s, pc)
#define SLEEP() sh_poll(s, 1)
#define GET_SR() (s->sr | t)
#define SET_SR(v)                                                                                                      \
    do {                                                                                                               \
        u32 v_ = (v);                                                                                                  \
        s->sr = v_ & 0x3f2;                                                                                            \
        t = v_ & 1;                                                                                                    \
    } while (0)
u32 sio_r8(SH2 *s, u32 a);
u32 sio_r16(SH2 *s, u32 a);
u32 sio_r32(SH2 *s, u32 a);
void sio_w8(SH2 *s, u32 a, u32 v);
void sio_w16(SH2 *s, u32 a, u32 v);
void sio_w32(SH2 *s, u32 a, u32 v);
INL u32 sr8(SH2 *s, u32 a) {
    u32 h = a >> 24;
    if (LIKELY((h & 0xdf) == 6)) return m8(sdram, a & 0x3ffff);
    if (h == 0xc0) return m8(s->da, a & 0xfff);
    if ((h & 0xdf) == 2) return m8(rom, a & 0x3fffff);
    return sio_r8(s, a);
}
INL u32 sr16(SH2 *s, u32 a) {
    u32 h = a >> 24;
    if (LIKELY((h & 0xdf) == 6)) return m16(sdram, a & 0x3fffe);
    if (h == 0xc0) return m16(s->da, a & 0xffe);
    if ((h & 0xdf) == 2) return m16(rom, a & 0x3ffffe);
    return sio_r16(s, a);
}
INL u32 sr32(SH2 *s, u32 a) {
    u32 h = a >> 24;
    if (LIKELY((h & 0xdf) == 6)) return m32a(sdram, a & 0x3fffc);
    if (h == 0xc0) return m32a(s->da, a & 0xffc);
    if ((h & 0xdf) == 2) return m32a(rom, a & 0x3ffffc);
    return sio_r32(s, a);
}
INL void sw8(SH2 *s, u32 a, u32 v) {
    u32 h = a >> 24;
    if (LIKELY((h & 0xdf) == 6))
        p8(sdram, a & 0x3ffff, v);
    else if (h == 0xc0)
        p8(s->da, a & 0xfff, v);
    else
        sio_w8(s, a, v);
}
INL void sw16(SH2 *s, u32 a, u32 v) {
    u32 h = a >> 24;
    if (LIKELY((h & 0xdf) == 6))
        p16(sdram, a & 0x3fffe, v);
    else if (h == 0xc0)
        p16(s->da, a & 0xffe, v);
    else
        sio_w16(s, a, v);
}
INL void sw32(SH2 *s, u32 a, u32 v) {
    u32 h = a >> 24;
    if (LIKELY((h & 0xdf) == 6))
        p32a(sdram, a & 0x3fffc, v);
    else if (h == 0xc0) {
        p32a(s->da, a & 0xffc, v);
        if (a == 0xc0000000u) s->ovl = 0;
    } else
        sio_w32(s, a, v);
}
#define R8(a) sr8(s, a)
#define R16(a) sr16(s, a)
#define R32(a) sr32(s, a)
#define W8(a, v) sw8(s, a, v)
#define W16(a, v) sw16(s, a, v)
#define W32(a, v) sw32(s, a, v)
#define DA16(o) m16(s->da, o)
#define MACL(n, m)                                                                                                     \
    do {                                                                                                               \
        s64 a_ = (s32)R32(n);                                                                                          \
        n += 4;                                                                                                        \
        s64 b_ = (s32)R32(m);                                                                                          \
        m += 4;                                                                                                        \
        u64 v_ = ((u64)mach << 32 | macl) + (u64)(a_ * b_);                                                            \
        mach = (u32)(v_ >> 32);                                                                                        \
        macl = (u32)v_;                                                                                                \
    } while (0)
#define MACW(n, m)                                                                                                     \
    do {                                                                                                               \
        s32 a_ = (s16)R16(n);                                                                                          \
        n += 2;                                                                                                        \
        s32 b_ = (s16)R16(m);                                                                                          \
        m += 2;                                                                                                        \
        u64 v_ = ((u64)mach << 32 | macl) + (u64)(s64)(a_ * b_);                                                       \
        mach = (u32)(v_ >> 32);                                                                                        \
        macl = (u32)v_;                                                                                                \
    } while (0)
#define DIV1(n, m)                                                                                                     \
    do {                                                                                                               \
        u32 q0 = s->sr >> 8 & 1, M_ = s->sr >> 9 & 1, q1 = n >> 31, o_;                                                \
        n = n << 1 | t;                                                                                                \
        o_ = n;                                                                                                        \
        u32 c_;                                                                                                        \
        if (q0 == M_) {                                                                                                \
            n = o_ - m;                                                                                                \
            c_ = n > o_;                                                                                               \
        } else {                                                                                                       \
            n = o_ + m;                                                                                                \
            c_ = n < o_;                                                                                               \
        }                                                                                                              \
        u32 q_ = q1 ^ c_ ^ M_;                                                                                         \
        s->sr = (s->sr & ~0x100) | q_ << 8;                                                                            \
        t = q_ == M_;                                                                                                  \
    } while (0)
#ifdef VR_DEBUG
void sh_unwind(SH2 *s, u32 want);
#define UNW(s, want) sh_unwind(s, want)
#else
#define UNW(s, want)
#endif
