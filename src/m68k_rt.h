// The 68000's state and memory for the translated code (gen/m68k_*.c).
#pragma once
#include "vr.h"
extern u32 R68[16], PC68, usp;
extern s32 fn;
extern u32 fz;
extern u8 fx, fv, fc, imask;
#define D0 R68[0]
#define D1 R68[1]
#define D2 R68[2]
#define D3 R68[3]
#define D4 R68[4]
#define D5 R68[5]
#define D6 R68[6]
#define D7 R68[7]
#define A0 R68[8]
#define A1 R68[9]
#define A2 R68[10]
#define A3 R68[11]
#define A4 R68[12]
#define A5 R68[13]
#define A6 R68[14]
#define A7 R68[15]
#define SET8(r, v) ((r) = ((r) & 0xffffff00u) | (u8)(v))
#define SET16(r, v) ((r) = ((r) & 0xffff0000u) | (u16)(v))

u32 io_r8(u32 a);
u32 io_r16(u32 a);
u32 io_r32(u32 a);
void io_w8(u32 a, u32 v);
void io_w16(u32 a, u32 v);
void io_w32(u32 a, u32 v);
INL u32 r8(u32 a) {
    a &= 0xffffff;
    if (LIKELY(a >= 0xe00000)) return m8(ram68, a & 0xffff);
    if (a - 0x880000u < 0x80000u) return m8(rom, a - 0x880000u);
    return io_r8(a);
}
INL u32 r16(u32 a) {
    a &= 0xffffff;
    if (LIKELY(a >= 0xe00000)) return m16(ram68, a & 0xfffe);
    if (a - 0x880000u < 0x80000u) return m16(rom, a - 0x880000u);
    return io_r16(a);
}
INL u32 r32(u32 a) {
    a &= 0xffffff;
    if (LIKELY(a >= 0xe00000 && (a & 0xffff) != 0xfffe)) return m32(ram68, a & 0xfffe);
    if (a - 0x880000u < 0x7fffeu) return m32(rom, a - 0x880000u);
    return io_r32(a);
}
INL void w8(u32 a, u32 v) {
    a &= 0xffffff;
    if (LIKELY(a >= 0xe00000))
        p8(ram68, a & 0xffff, v);
    else
        io_w8(a, v);
}
INL void w16(u32 a, u32 v) {
    a &= 0xffffff;
    if (LIKELY(a >= 0xe00000))
        p16(ram68, a & 0xfffe, v);
    else
        io_w16(a, v);
}
INL void w32(u32 a, u32 v) {
    a &= 0xffffff;
    if (LIKELY(a >= 0xe00000 && (a & 0xffff) != 0xfffe))
        p32(ram68, a & 0xfffe, v);
    else
        io_w32(a, v);
}
#define k8 r8
#define k16 r16
#define k32 r32
#define j8 w8
#define j16 w16
#define j32 w32

struct Fn68 {
    u32 off;
    void (*fn)(void);
};
extern const struct Fn68 fn68_table[];
extern const int fn68_count;
void call68(u32 addr); // jumps to the function at a 68000 address
void idle68(u32 pc);   // the code waits in a loop: let the rest of the machine run
void m68k_stop(u32 sr);
void m68k_reset(void);
void set_sr(u32 v);
u32 get_sr(void);
INL void set_ccr(u32 v) {
    fc = v & 1;
    fv = v >> 1 & 1;
    fz = !(v & 4);
    fn = v & 8 ? -1 : 0;
    fx = v >> 4 & 1;
}
#define POLL68(pc) idle68(pc)
#define PUSH32(v) (A7 -= 4, w32(A7, (v)))
#define CALL68(f, ret)                                                                                                 \
    do {                                                                                                               \
        PUSH32(ret);                                                                                                   \
        f();                                                                                                           \
        if (UNLIKELY(PC68 != (ret))) return;                                                                           \
    } while (0)
#define CALLDYN(a, ret)                                                                                                \
    do {                                                                                                               \
        u32 a_ = (a);                                                                                                  \
        PUSH32(ret);                                                                                                   \
        call68(a_);                                                                                                    \
        if (UNLIKELY(PC68 != (ret))) return;                                                                           \
    } while (0)
#define RET68()                                                                                                        \
    do {                                                                                                               \
        PC68 = r32(A7);                                                                                                \
        A7 += 4;                                                                                                       \
        return;                                                                                                        \
    } while (0)
#define RTE68()                                                                                                        \
    do {                                                                                                               \
        set_sr(r16(A7));                                                                                               \
        PC68 = r32(A7 + 2);                                                                                            \
        A7 += 6;                                                                                                       \
        return;                                                                                                        \
    } while (0)

// Shifts by a register count and the rest that is rare: with all their flags.
#define SHIFTS(B, U, S)                                                                                                \
    INL U m68k_lsl##B(U d, u32 n) {                                                                                    \
        U r = n < B ? (U)((u32)d << n) : 0;                                                                            \
        fv = 0;                                                                                                        \
        if (n) {                                                                                                       \
            fc = fx = n <= B ? d >> (B - n) & 1 : 0;                                                                   \
        } else                                                                                                         \
            fc = 0;                                                                                                    \
        fn = (S)r;                                                                                                     \
        fz = r;                                                                                                        \
        return r;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_lsr##B(U d, u32 n) {                                                                                    \
        U r = n < B ? (U)(d >> n) : 0;                                                                                 \
        fv = 0;                                                                                                        \
        if (n) {                                                                                                       \
            fc = fx = n <= B ? d >> (n - 1) & 1 : 0;                                                                   \
        } else                                                                                                         \
            fc = 0;                                                                                                    \
        fn = (S)r;                                                                                                     \
        fz = r;                                                                                                        \
        return r;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_asr##B(U d, u32 n) {                                                                                    \
        U r = (U)((S)d >> (n < B ? n : B - 1));                                                                        \
        fv = 0;                                                                                                        \
        if (n)                                                                                                         \
            fc = fx = (S)d >> (n <= B ? n - 1 : B - 1) & 1;                                                            \
        else                                                                                                           \
            fc = 0;                                                                                                    \
        fn = (S)r;                                                                                                     \
        fz = r;                                                                                                        \
        return r;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_asl##B(U d, u32 n) {                                                                                    \
        U r = n < B ? (U)((u32)d << n) : 0;                                                                            \
        if (n) {                                                                                                       \
            fc = fx = n <= B ? d >> (B - n) & 1 : 0;                                                                   \
            if (n >= B)                                                                                                \
                fv = d != 0;                                                                                           \
            else {                                                                                                     \
                U m = (U) ~((1ull << (B - 1 - n)) - 1), t = d & m;                                                     \
                fv = t != 0 && t != m;                                                                                 \
            }                                                                                                          \
        } else                                                                                                         \
            fc = fv = 0;                                                                                               \
        fn = (S)r;                                                                                                     \
        fz = r;                                                                                                        \
        return r;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_rol##B(U d, u32 n) {                                                                                    \
        u32 k = n & (B - 1);                                                                                           \
        U r = k ? (U)((u32)d << k | (u32)d >> (B - k)) : d;                                                            \
        fv = 0;                                                                                                        \
        fc = n ? r & 1 : 0;                                                                                            \
        fn = (S)r;                                                                                                     \
        fz = r;                                                                                                        \
        return r;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_ror##B(U d, u32 n) {                                                                                    \
        u32 k = n & (B - 1);                                                                                           \
        U r = k ? (U)((u32)d >> k | (u32)d << (B - k)) : d;                                                            \
        fv = 0;                                                                                                        \
        fc = n ? r >> (B - 1) & 1 : 0;                                                                                 \
        fn = (S)r;                                                                                                     \
        fz = r;                                                                                                        \
        return r;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_roxl##B(U d, u32 n) {                                                                                   \
        n %= B + 1;                                                                                                    \
        while (n--) {                                                                                                  \
            u8 c = d >> (B - 1) & 1;                                                                                   \
            d = (U)(d << 1 | fx);                                                                                      \
            fx = c;                                                                                                    \
        }                                                                                                              \
        fc = fx;                                                                                                       \
        fv = 0;                                                                                                        \
        fn = (S)d;                                                                                                     \
        fz = d;                                                                                                        \
        return d;                                                                                                      \
    }                                                                                                                  \
    INL U m68k_roxr##B(U d, u32 n) {                                                                                   \
        n %= B + 1;                                                                                                    \
        while (n--) {                                                                                                  \
            u8 c = d & 1;                                                                                              \
            d = (U)(d >> 1 | (U)((u32)fx << (B - 1)));                                                                 \
            fx = c;                                                                                                    \
        }                                                                                                              \
        fc = fx;                                                                                                       \
        fv = 0;                                                                                                        \
        fn = (S)d;                                                                                                     \
        fz = d;                                                                                                        \
        return d;                                                                                                      \
    }
SHIFTS(8, u8, s8)
SHIFTS(16, u16, s16)
SHIFTS(32, u32, s32)
INL u32 m68k_divu(u32 d, u32 s) {
    fc = 0;
    if (!s) return d;
    u32 q = d / s;
    if (q > 0xffff) {
        fv = 1;
        fn = -1;
        fz = 1;
        return d;
    }
    fv = 0;
    fn = (s16)q;
    fz = q;
    return (d % s) << 16 | q;
}
INL u32 m68k_divs(u32 d, u32 s_) {
    s32 s = (s16)s_;
    fc = 0;
    if (!s) return d;
    if (d == 0x80000000u && s == -1) {
        fv = 0;
        fn = 0;
        fz = 0;
        return 0;
    }
    s32 q = (s32)d / s;
    if (q != (s16)q) {
        fv = 1;
        fn = -1;
        fz = 1;
        return d;
    }
    fv = 0;
    fn = q;
    fz = q;
    return (u32)((s32)d % s) << 16 | (u16)q;
}
INL u8 m68k_abcd(u32 s, u32 d) {
    u32 r = (s & 15) + (d & 15) + fx;
    if (r > 9) r += 6;
    r += (s & 0xf0) + (d & 0xf0);
    fc = fx = r > 0x99;
    if (fx) r -= 0xa0;
    fn = (s8)r;
    fz |= (u8)r;
    fv = 0;
    return (u8)r;
}
INL u8 m68k_sbcd(u32 s, u32 d) {
    u32 r = (d & 15) - (s & 15) - fx;
    if (r > 9) r -= 6;
    r += (d & 0xf0) - (s & 0xf0);
    fc = fx = r > 0x99;
    if (fx) r += 0xa0;
    fn = (s8)r;
    fz |= (u8)r;
    fv = 0;
    return (u8)r;
}
