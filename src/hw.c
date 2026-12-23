// 68000 and SH-2 accesses outside the plain memories.
#include <stdio.h>
#include <stdlib.h>
#include "hw.h"
#include "md.h"
#include "geo.h"
#include "poly.h"
#include "m68k_rt.h"
#include "sh2_rt.h"
u16 regs32[0x20], vdp32[8], pal32[256];
struct Vdp vdp;
u16 pad[2];
u32 frames;
u8 ram68[0x10000] __attribute__((aligned(64))), sdram[0x40000] __attribute__((aligned(64))),
    fbuf[2][0x20000] __attribute__((aligned(64)));
u8 *rom, *fb_w = fbuf[0];
static u8 z80ram[0x2000], ymreg[2], io_ctl[3], io_dat[3], padcnt[2];
static u32 bank;

// ---- 32X frame buffer: zero bytes never land, through the overwrite image zero bytes of words do not either
// (kept in the console's own byte order, so that the graphics chip can read them as they are)
#define SW16(v) ((u16)((v) << 8 | ((v) >> 8 & 255)))
// Which 32-byte pieces of each 512 bytes may hold something: only those are taken from there for a race's picture.
u16 fb_mark[2][256];
static u16 *marks = fb_mark[0];
#define MARK(a) (marks[(a) >> 9] |= 1 << ((a) >> 5 & 15))
void fb_byte(u32 a, u32 v) {
    a &= 0x1ffff;
    if (v & 255) fb_w[a] = (u8)v, MARK(a);
}
void fb_word(u32 a, u32 v, int over) {
    a &= 0x1fffe;
    MARK(a);
    if (over) {
        if (v & 0xff00) fb_w[a] = (u8)(v >> 8);
        if (v & 255) fb_w[a + 1] = (u8)v;
    } else
        p16(fb_w, a, SW16(v));
}
void on_flip(void);
// The game chooses the frame to show; the other one becomes the one it draws in. This is where a new picture is born.
static void fb_select(u32 v) {
    if ((v ^ vdp32[5]) & 1) {
        on_flip();
        scr_dirty = 1;
        geo_flip(v & 1);
        poly_flip(v & 1);
    }
    vdp32[5] = (vdp32[5] & ~1) | (v & 1);
    fb_w = fbuf[!(v & 1)];
    marks = fb_mark[!(v & 1)];
} // FS names the frame on the screen
// The 32X's VDP registers. It is never busy here, so waiting for it takes no time.
static u32 vdp32_r(u32 r) {
    if (r == 0) return vdp32[0] | 0x8000;
    if (r == 0xa) return (vdp32[5] & 1) | (vdp.vb ? 0x8000 : 0) | 0x2000;
    return vdp32[r >> 1];
}
// memset for the frame buffer: whole lines of the cache are not read from memory first.
static void wipe(u32 a, u32 v, u32 n) { // (never past the end of 512 bytes)
    u8 *p = fb_w + a;
    if (v & 255)
        marks[a >> 9] = 0xffff;
    else {
        u32 from = (a & 511) + 31 >> 5, to = (a & 511) + n >> 5; // (the pieces wiped whole)
        if (from < to) marks[a >> 9] &= ~((1u << to) - (1u << from));
    }
    u32 head = -(uintptr_t)p & 63;
    if (head > n) head = n;
    if (head) memset(p, v, head);
    p += head;
    n -= head;
    u32 w = (v & 255) * 0x01010101u;
    for (; n >= 64; n -= 64, p += 64) {
        LINE_NEW(p);
        u32a *o = (u32a *)p;
        o[0] = o[1] = o[2] = o[3] = o[4] = o[5] = o[6] = o[7] = w;
        o[8] = o[9] = o[10] = o[11] = o[12] = o[13] = o[14] = o[15] = w;
    }
    if (n) memset(p, v, n);
}
static void vdp32_w(u32 r, u32 v) {
    if (r == 0xa) {
        fb_select(v);
        return;
    }
    vdp32[r >> 1] = (u16)v;
    if (r == 8) { // auto fill: `length` words, the address counts inside its 256-word page
        u32 a = vdp32[3], n = (vdp32[2] & 255) + 1, r = 256 - (a & 255), k = n < r ? n : r;
        u16 w = SW16(v & 0xffff);
        if ((v & 255) == (v >> 8 & 255)) {
            wipe(a * 2, v, k * 2);
            if (n > k) wipe((a & 0xff00) * 2, v, (n - k) * 2);
        } else {
            marks[a >> 8] = 0xffff;
            for (u32 i = 0; i < k; i++) p16(fb_w, (a + i) * 2, w);
            for (u32 i = 0; i < n - k; i++) p16(fb_w, ((a & 0xff00) + i) * 2, w);
        }
        vdp32[3] = (u16)((a & 0xff00) | ((a + n) & 255));
    }
}

// ---- the 68000's FIFO to the SH-2's DMA channel 0
static u16 fifo[4096];
static u32 fifo_r, fifo_w;
// Moves what the 68000 has sent into SH-2 memory, as far as the DMA channel is set up for it.
static void dreq_run(void) {
    SH2 *s = &msh2;
    if ((s->dma[0].chcr & 0x203) != 1 || !(s->dmaor & 1)) return;
    while (fifo_r != fifo_w && s->dma[0].tcr) {
        sw16(s, s->dma[0].dar, fifo[fifo_r++ & 4095]);
        int dm = s->dma[0].chcr >> 14 & 3;
        s->dma[0].dar += dm == 1 ? 2 : dm == 2 ? -2 : 0;
        s->dma[0].tcr--;
    }
    if (!s->dma[0].tcr) s->dma[0].chcr |= 2;
}
// One word from the 68000 into the FIFO.
void dreq_word(u32 v) {
    if (!(regs32[3] & 4)) return;
    fifo[fifo_w++ & 4095] = (u16)v;
    if (regs32[8]) {
        if (!--regs32[8]) regs32[3] &= ~4;
    }
    dreq_run();
}

// The 68000's copy of 128 words from its RAM (A1) to the FIFO (A2). Nearly always the DMA channel waits for them: then
// they go straight to where it would put them.
void gen_188ec(void);
void f_188ec(void) {
    SH2 *s = &msh2;
    u32 a = A1 & 0xffffff, to = s->dma[0].dar, n = 128;
    if (A2 != 0xa15112u || a < 0xe00000 || (a & 0xffff) > 0x10000 - 2 * n || (a & 1) || !(regs32[3] & 4) ||
        fifo_r != fifo_w || (s->dma[0].chcr & 0xc203) != 0x4001 || !(s->dmaor & 1) || s->dma[0].tcr < n ||
        (regs32[8] && regs32[8] < n) || (to >> 24 & 0xdf) != 6 || (to & 0x3ffff) > 0x40000 - 2 * n || (to & 1)) {
        gen_188ec();
        return;
    }
    memcpy(sdram + (to & 0x3fffe), ram68 + (a & 0xfffe), 2 * n);
    A1 += 2 * n;
    s->dma[0].dar = to + 2 * n;
    if (!(s->dma[0].tcr -= n)) s->dma[0].chcr |= 2;
    if (regs32[8] && !(regs32[8] -= n)) regs32[3] &= ~4;
    PC68 = r32(A7);
    A7 += 4;
}

// ---- 32X system registers, both sides
#include "sound.h"
// The 32X system registers: interrupts, the communication words the processors talk through, PWM.
static u32 sys_r(u32 r) {
    switch (r) {
    case 0x34:
    case 0x36:
    case 0x38: return sound_pwm_status();
    case 0: return regs32[0] | 0x80;
    case 6: return regs32[3] & 7;
    default: return regs32[r >> 1];
    }
}
static void sys_w(u32 r, u32 v) {
    if (r >= 0x20 && r < 0x30) {
        regs32[r >> 1] = (u16)v;
        return;
    }
    if (r >= 0x30) {
        regs32[r >> 1] = (u16)v;
        sound_pwm(r - 0x30, v);
        return;
    }
    if (r == 0x12) {
        dreq_word(v);
        return;
    }
    if (r == 4) bank = v & 3;
    if (r == 6 && !(v & 4) && regs32[3] & 4) fifo_r = fifo_w;
    regs32[r >> 1] = (u16)v;
}

// ---- pads (6 buttons)
static u32 pad_r(int n) {
    u32 b = ~pad[n], th = io_dat[n] & 0x40;
    int c = padcnt[n];
    u32 v; // pad bits: UDLR B C A S Z Y X M
    if (th)
        v = c == 3 ? (b & 0x30) | (b >> 8 & 15) : (b & 0x3f);
    else
        v = c == 2 ? (b >> 2 & 0x30) : c == 3 ? (b >> 2 & 0x30) | 15 : (b >> 2 & 0x30) | (b & 3);
    return v | th;
}
static u32 a1_r8(u32 a) {
    switch (a & 0x1f) {
    case 1: return 0xa0;
    case 3: return pad_r(0);
    case 5: return pad_r(1);
    case 7: return 0x7f;
    case 9: return io_ctl[0];
    case 0xb: return io_ctl[1];
    case 0xd: return io_ctl[2];
    }
    return 0;
}
static void a1_w8(u32 a, u32 v) {
    switch (a & 0x1f) {
    case 3:
    case 5: {
        int n = (a & 0x1f) == 5;
        if (v & 0x40 && !(io_dat[n] & 0x40)) padcnt[n] = (padcnt[n] + 1) & 7;
        io_dat[n] = (u8)v;
        break;
    }
    case 9:
    case 0xb:
    case 0xd: io_ctl[((a & 0x1f) - 9) / 2] = (u8)v;
    }
}
void pads_blank(void) { padcnt[0] = padcnt[1] = 0; }

static u32 bad_r(u32 a, int n) {
    static int k;
    if (k++ < 40) fprintf(stderr, "68k read%d %06x (pc about %06x)\n", n, a, PC68);
    return 0;
}
static void bad_w(u32 a, u32 v, int n) {
    static int k;
    if (k++ < 40) fprintf(stderr, "68k write%d %06x = %x (pc about %06x)\n", n, a, v, PC68);
}

u32 io_r16(u32 a) {
    a &= 0xfffffe;
    if (a - 0x900000 < 0x100000) { // (nearly all: the cartridge through its window)
        u32 o = (bank << 20) + (a & 0xfffff);
        return m16(rom, o < ROM_SIZE ? o : o - ROM_SIZE);
    }
    if (a >= 0xe00000) return m16(ram68, a & 0xfffe);
    if (a >= 0xc00000) return vdp_r16(a);
    if (a >= 0xa15100 && a < 0xa15140) return sys_r(a & 0x3f);
    if (a >= 0xa15180 && a < 0xa15190) return vdp32_r(a & 15);
    if (a >= 0xa15200 && a < 0xa15400) return pal32[(a & 0x1ff) >> 1];
    if (a >= 0xa00000 && a < 0xa10000) return io_r8(a) << 8;
    if (a >= 0xa10000 && a < 0xa10020) return a1_r8(a | 1);
    if (a == 0xa11100) return 0; // the Z80 bus is always granted
    if (a >= 0x880000) return m16(rom, a - 0x880000);
    if (a >= 0x840000 && a < 0x880000) return SW16(m16(fb_w, a & 0x1fffe));
    if (a < ROM_SIZE) return m16(rom, a);
    return bad_r(a, 16);
}
u32 io_r8(u32 a) {
    a &= 0xffffff;
    if (a >= 0xa00000 && a < 0xa04000) return sound_z80_r(a & 0x1fff);
    if (a >= 0xa04000 && a < 0xa04004) return 0; // the FM chip is never busy
    if (a >= 0xa10000 && a < 0xa10020) return a1_r8(a | 1);
    if (a >= 0xa130f0 && a < 0xa13100) return 0;
    u32 v = io_r16(a);
    return a & 1 ? v & 255 : v >> 8;
}
u32 io_r32(u32 a) {
    u32 v = r16(a) << 16;
    return v | r16(a + 2);
}
void io_w8(u32 a, u32 v) {
    a &= 0xffffff;
    v &= 255;
    if (a >= 0xa15100 && a < 0xa15140) {
        u32 r = a & 0x3e;
        if (r == 0) {
            if (a & 1)
                regs32[0] = (regs32[0] & 0xff00) | v;
            else
                regs32[0] = (regs32[0] & 255) | v << 8;
            return;
        }
        u32 o = regs32[r >> 1];
        sys_w(r, a & 1 ? (o & 0xff00) | v : (o & 255) | v << 8);
        return;
    }
    if (a >= 0xa15180 && a < 0xa15190) {
        u32 r = a & 14, o = vdp32[r >> 1];
        if (r == 10 && !(a & 1)) return;
        vdp32_w(r, a & 1 ? (o & 0xff00) | v : (o & 255) | v << 8);
        return;
    }
    if (a >= 0x840000 && a < 0x880000) {
        fb_byte(a, v);
        return;
    }
    if (a >= 0xa00000 && a < 0xa04000) {
        sound_z80(a & 0x1fff, v);
        return;
    }
    if (a >= 0xa04000 && a < 0xa04004) {
        if (a & 1)
            sound_ym(a >> 1 & 1, ymreg[a >> 1 & 1], v);
        else
            ymreg[a >> 1 & 1] = (u8)v;
        return;
    }
    if (a >= 0xa10000 && a < 0xa10020) {
        a1_w8(a | 1, v);
        return;
    }
    if (a >= 0xa11100 && a < 0xa11300) return;
    if (a >= 0xa130f0 && a < 0xa13100) return;
    if (a >= 0xc00010 && a < 0xc00018) {
        sound_psg(v);
        return;
    }
    if (a >= 0xc00000 && a < 0xc00010) {
        vdp_w16(a & ~1, v << 8 | v);
        return;
    }
    if (a >= 0xa15200 && a < 0xa15400) {
        u16 *p = &pal32[(a & 0x1ff) >> 1];
        *p = a & 1 ? (*p & 0xff00) | v : (*p & 255) | v << 8;
        return;
    }
    bad_w(a, v, 8);
}
void io_w16(u32 a, u32 v) {
    a &= 0xfffffe;
    v &= 0xffff;
    if (a >= 0xe00000) {
        p16(ram68, a & 0xfffe, v);
        return;
    }
    if (a >= 0xc00000 && a < 0xc00010) {
        vdp_w16(a, v);
        return;
    }
    if (a >= 0xa15100 && a < 0xa15140) {
        sys_w(a & 0x3e, v);
        return;
    }
    if (a >= 0xa15180 && a < 0xa15190) {
        vdp32_w(a & 14, v);
        return;
    }
    if (a >= 0xa15200 && a < 0xa15400) {
        pal32[(a & 0x1ff) >> 1] = (u16)v;
        return;
    }
    if (a >= 0x840000 && a < 0x880000) {
        fb_word(a, v, a >> 17 & 1);
        return;
    }
    if (a >= 0xa00000 && a < 0xa04000) {
        sound_z80(a & 0x1fff, v >> 8);
        return;
    }
    if (a >= 0xa04000 && a < 0xa04004) {
        io_w8(a, v >> 8);
        return;
    }
    if (a >= 0xa11100 && a < 0xa11300) return;
    if (a >= 0xa10000 && a < 0xa10020) {
        a1_w8(a | 1, v & 255);
        return;
    }
    if (a >= 0xc00010 && a < 0xc00018) {
        sound_psg(v & 255);
        return;
    }
    if (a >= 0xa130f0 && a < 0xa13100) return;
    bad_w(a, v, 16);
}
void io_w32(u32 a, u32 v) {
    w16(a, v >> 16);
    w16(a + 2, v);
}

// ---- the SH-2 side
static u32 divu_r(SH2 *s, u32 r) {
    switch (r & 0x1c) {
    case 0: return s->dvsr;
    case 4:
    case 0x14: return s->dvl;
    case 8: return s->dvcr;
    case 0x10: return s->dvh;
    case 0x18: return s->dvh2;
    default: return s->dvl2;
    }
}
// The SH-2's division unit: the result is there at once.
static void divu_w(SH2 *s, u32 r, u32 v) {
    s64 q, d;
    s32 b;
    switch (r & 0x1c) {
    case 0: s->dvsr = v; return;
    case 8: s->dvcr = v; return;
    case 0x10: s->dvh = v; return;
    case 4:
        d = (s32)v;
        s->dvh = (u32)((s32)v >> 31);
        break;
    case 0x14: d = (s64)((u64)s->dvh << 32 | v); break;
    default: return;
    }
    b = (s32)s->dvsr;
    if (!b) {
        s->dvl = s->dvl2 = d < 0 ? 0x80000000u : 0x7fffffff;
        s->dvcr |= 1;
        s->dvh2 = s->dvh;
        return;
    }
    if (b == -1)
        q = (s64)(0 - (u64)d);
    else
        q = d / b;
    s->dvh = s->dvh2 = (u32)(b == -1 ? 0 : d - q * b);
    if (q != (s32)q && (r & 0x1c) == 0x14) {
        q = q < 0 ? (s32)0x80000000 : 0x7fffffff;
        s->dvcr |= 1;
    }
    s->dvl = s->dvl2 = (u32)q;
}
// An SH-2 DMA transfer, done at once.
static void dma_go(SH2 *s, int c) {
    u32 k = s->dma[c].chcr;
    if ((k & 3) != 1 || !(s->dmaor & 1)) return;
    if (!(k & 0x200)) {
        if (c == 0) dreq_run();
        return;
    } // external request: the FIFO, or the PWM (unused)
    int ts = k >> 10 & 3, sz = ts == 3 ? 4 : 1 << ts, sm = k >> 12 & 3, dm = k >> 14 & 3;
    u32 n = s->dma[c].tcr & 0xffffff, sa = s->dma[c].sar, da = s->dma[c].dar;
    int si = sm == 1 ? sz : sm == 2 ? -sz : 0, di = dm == 1 ? sz : dm == 2 ? -sz : 0;
    if (ts == 3) si = 4;
    if (!n) n = 0x1000000;
    while (n--) {
        if (sz == 4)
            sw32(s, da, sr32(s, sa));
        else if (sz == 2)
            sw16(s, da, sr16(s, sa));
        else
            sw8(s, da, sr8(s, sa));
        sa += si;
        da += di;
    }
    s->dma[c].sar = sa;
    s->dma[c].dar = da;
    s->dma[c].tcr = 0;
    s->dma[c].chcr |= 2;
}
static u32 sbad_r(SH2 *s, u32 a, int n) {
    static int k;
    if (k++ < 40) fprintf(stderr, "sh2%d read%d %08x\n", s->cpu, n, a);
    return 0;
}
static void sbad_w(SH2 *s, u32 a, u32 v, int n) {
    static int k;
    if (k++ < 40) fprintf(stderr, "sh2%d write%d %08x = %x\n", s->cpu, n, a, v);
}
static int fb_area(u32 a) {
    u32 h = a >> 24;
    return (h & 0xdf) == 4;
}
static int reg_area(u32 a) { return (a & 0xdfff0000) == 0; }
u32 sio_r16(SH2 *s, u32 a) {
    a &= ~1u;
    if (fb_area(a)) return SW16(m16(fb_w, a & 0x1fffe));
    if (reg_area(a)) {
        u32 r = a & 0x7fff;
        if (r >= 0x4000 && r < 0x4040) {
            r &= 0x3e;
            if (r == 0) return 0x200 | (regs32[0] & 0x8000);
            return r >= 0x30 ? sys_r(r) : regs32[r >> 1];
        }
        if (r >= 0x4100 && r < 0x4110) return vdp32_r(r & 15);
        if (r >= 0x4200 && r < 0x4400) return pal32[(r & 0x1ff) >> 1];
    }
    if (a >= 0xffffff00u && a < 0xffffff20u) {
        u32 v = divu_r(s, a);
        return a & 2 ? v & 0xffff : v >> 16;
    }
    if (a >= 0xfffffe00u)
        return a >= 0xffffff80u ? (a & 2 ? sio_r32(s, a & ~3u) & 0xffff : sio_r32(s, a & ~3u) >> 16) : 0;
    return sbad_r(s, a, 16);
}
u32 sio_r8(SH2 *s, u32 a) {
    if (a >= 0xfffffe00u && a < 0xffffff00u) return 0;
    u32 v = sio_r16(s, a);
    return a & 1 ? v & 255 : v >> 8;
}
u32 sio_r32(SH2 *s, u32 a) {
    if (a >= 0xffffff00u) {
        if (a < 0xffffff40u) return divu_r(s, a);
        if (a >= 0xffffff80u && a < 0xffffffa0u) {
            int c = a >> 4 & 1;
            u32 *p = &s->dma[c].sar;
            return p[a >> 2 & 3];
        }
        if (a == 0xffffffb0u) return s->dmaor;
        return 0;
    }
    if (a >= 0xfffffe00u) return 0;
    return sio_r16(s, a) << 16 | sio_r16(s, a + 2);
}
void sio_w16(SH2 *s, u32 a, u32 v) {
    a &= ~1u;
    v &= 0xffff;
    if (fb_area(a)) {
        fb_word(a, v, a >> 17 & 1);
        return;
    }
    if (reg_area(a)) {
        u32 r = a & 0x7fff;
        if (r >= 0x4000 && r < 0x4040) {
            r &= 0x3e;
            if (r >= 0x20) sys_w(r, v);
            return;
        }
        if (r >= 0x4100 && r < 0x4110) {
            vdp32_w(r & 14, v);
            return;
        }
        if (r >= 0x4200 && r < 0x4400) {
            pal32[(r & 0x1ff) >> 1] = (u16)v;
            return;
        }
    }
    if (a >= 0xfffffe00u || a >> 28 == 4 || a >> 28 == 6 || (a >> 24 >= 8 && a >> 24 < 0x20))
        return; // (the game clears past an area that is not there)
    sbad_w(s, a, v, 16);
}
void sio_w8(SH2 *s, u32 a, u32 v) {
    if (fb_area(a)) {
        fb_byte(a, v);
        return;
    }
    if (reg_area(a) && (a & 0x7fff) >= 0x4000 && (a & 0x7fff) < 0x4400) {
        u32 r = a & 0x7ffe, o;
        if (r < 0x4040)
            o = regs32[(r & 0x3f) >> 1];
        else if (r < 0x4110) {
            if (r == 0x410a && !(a & 1)) return;
            o = vdp32[(r & 15) >> 1];
        } else
            o = pal32[(r & 0x1ff) >> 1];
        sio_w16(s, a, a & 1 ? (o & 0xff00) | (v & 255) : (o & 255) | (v & 255) << 8);
        return;
    }
    if (a >= 0xfffffe00u) return;
    sbad_w(s, a, v, 8);
}
void sio_w32(SH2 *s, u32 a, u32 v) {
    if (a >= 0xffffff00u) {
        if (a < 0xffffff40u) {
            divu_w(s, a, v);
            return;
        }
        if (a >= 0xffffff80u && a < 0xffffffa0u) {
            int c = a >> 4 & 1;
            u32 *p = &s->dma[c].sar;
            if ((a >> 2 & 3) == 3) {
                s->dma[c].chcr = (v & 0xfffd) | (s->dma[c].chcr & v & 2);
                dma_go(s, c);
            } else
                p[a >> 2 & 3] = v;
            return;
        }
        if (a == 0xffffffb0u) {
            s->dmaor = v;
            dma_go(s, 0);
            dma_go(s, 1);
        }
        return;
    }
    if (a >= 0xfffffe00u || a >> 28 == 4 || a >> 28 == 6) return;
    sio_w16(s, a, v >> 16);
    sio_w16(s, a + 2, v);
}
