// The Mega Drive's VDP: ports, DMA, and a plain renderer of the whole picture (its layers and the 32X's) for the tests.
#include <stdlib.h>
#include "hw.h"
#include "m68k_rt.h"
#include "md.h"
extern int hint_on;
static void put(u32 v) {
    u32 a = vdp.addr & 0xffff;
    v &= 0xffff; // (md_sync looks at what has really changed by the end of the field)
    switch (vdp.code & 15) {
    case 1:
        if (a & 1) v = (v << 8 | v >> 8) & 0xffff;
        if (vdp.vram[a >> 1] != v) {
            vdp.vram[a >> 1] = (u16)v;
            vr_touch[a >> 11] = 1;
        }
        break;
    case 3: vdp.cram[a >> 1 & 63] = (u16)v; break;
    case 5:
        if ((a >> 1 & 63) < 40) vdp.vsram[a >> 1 & 63] = (u16)v;
        break;
    }
    vdp.addr = (vdp.addr & 0x10000) | ((a + vdp.reg[15]) & 0xffff);
}
static u32 src16(u32 a) {
    a &= 0xfffffe;
    return a >= 0xe00000 ? m16(ram68, a & 0xfffe) : a < ROM_SIZE ? m16(rom, a) : r16(a);
}
// The VDP's DMA: memory to VRAM, CRAM or VSRAM, fills and copies, done at once.
static void dma(void) {
    u32 len = vdp.reg[19] | vdp.reg[20] << 8, src = vdp.reg[21] | vdp.reg[22] << 8 | (u32)vdp.reg[23] << 16;
    if (!len) len = 0x10000;
    switch (vdp.reg[23] >> 6) {
    case 0:
    case 1:
        src = (src & 0x7fffff) << 1;
        {
            u32 hi = src & 0xfe0000;
            while (len--) {
                put(src16(src));
                src = hi | ((src + 2) & 0x1ffff);
            }
        }
        src >>= 1;
        vdp.reg[21] = src;
        vdp.reg[22] = src >> 8;
        break;
    case 2: vdp.fill = 1; return;
    case 3:
        src &= 0xffff;
        memset(vr_touch, 1, 32);
        while (len--) {
            u8 *m = (u8 *)vdp.vram;
            m[(vdp.addr & 0xffff) ^ 1] = m[src ^ 1];
            src = (src + 1) & 0xffff;
            vdp.addr = (vdp.addr + vdp.reg[15]) & 0xffff;
        }
        break;
    }
    vdp.reg[19] = vdp.reg[20] = 0;
}
u32 vdp_r16(u32 a) {
    a &= 0x1e;
    if (a < 4) {
        u32 v = 0, x = vdp.addr & 0xffff;
        switch (vdp.code & 15) {
        case 0: v = vdp.vram[x >> 1]; break;
        case 8: v = vdp.cram[x >> 1 & 63]; break;
        case 4: v = (x >> 1 & 63) < 40 ? vdp.vsram[x >> 1 & 63] : 0;
        }
        vdp.addr = (x + vdp.reg[15]) & 0xffff;
        vdp.pending = 0;
        return v;
    }
    if (a < 8) {
        vdp.pending = 0;
        return 0x3600 | (vdp.vb ? 8 : 0) | (vdp.reg[1] & 0x40 ? 0 : 8);
    }
    if (a < 0x10) return (vdp.vb ? 0xe0 : 0x40) << 8 | 0x40;
    return 0xffff;
}
void vdp_w16(u32 a, u32 v) {
    a &= 0x1e;
    v &= 0xffff;
    if (a < 4) {
        vdp.pending = 0;
        if (vdp.fill) {
            vdp.fill = 0;
            put(v);
            vdp.addr = (vdp.addr - vdp.reg[15]) & 0xffff;
            u32 len = vdp.reg[19] | vdp.reg[20] << 8;
            if (!len) len = 0x10000;
            if ((vdp.code & 15) == 1) {
                memset(vr_touch, 1, 32);
                u8 *m = (u8 *)vdp.vram;
                while (len--) {
                    m[vdp.addr & 0xffff] = v >> 8;
                    vdp.addr = (vdp.addr + vdp.reg[15]) & 0xffff;
                }
            } else
                while (len--) put(v);
            vdp.reg[19] = vdp.reg[20] = 0;
            return;
        }
        put(v);
        return;
    }
    if (a >= 8) return;
    if (vdp.pending) {
        vdp.pending = 0;
        vdp.addr = (vdp.addr & 0x3fff) | (v & 3) << 14;
        vdp.code = (vdp.code & 3) | (v >> 2 & 0x3c);
        if (vdp.code & 0x20 && vdp.reg[1] & 0x10) dma();
        return;
    }
    if ((v & 0xc000) == 0x8000) {
        u32 r = v >> 8 & 31;
        if (r < 24) vdp.reg[r] = (u8)v;
        vdp.code = 0;
        return;
    }
    vdp.pending = 1;
    vdp.addr = (vdp.addr & 0xc000) | (v & 0x3fff);
    vdp.code = (vdp.code & 0x3c) | v >> 14;
}

// ---- renderer
static u32 tile_px(u32 tile, u32 x, u32 y) {
    if (tile & 0x800) x = 7 - x;
    if (tile & 0x1000) y = 7 - y;
    u32 w = vdp.vram[((tile & 0x7ff) * 16 + y * 2 + (x >> 2)) & 0x7fff];
    return w >> (12 - 4 * (x & 3)) & 15;
}
static void plane_line(int k, int y, int w, u8 *px, u8 *pri) {
    static const int sz[4] = {32, 64, 64, 128};
    int pw = sz[vdp.reg[16] & 3], ph = sz[vdp.reg[16] >> 4 & 3];
    u32 nt = k ? (vdp.reg[4] & 7) << 13 : (vdp.reg[2] & 0x38) << 10, hs = (vdp.reg[13] & 0x3f) << 10;
    int hm = vdp.reg[11] & 3;
    hs += hm == 0 ? 0 : hm == 1 ? (y & 7) * 4 : hm == 2 ? (y & ~7) * 4 : y * 4;
    int sx = vdp.vram[(hs >> 1) + k & 0x7fff] & 0x3ff;
    int wx = (vdp.reg[17] & 31) * 16, wy = (vdp.reg[18] & 31) * 8, wr = vdp.reg[17] & 0x80, wd = vdp.reg[18] & 0x80;
    int full = wd ? y >= wy : y < wy;
    for (int x = 0; x < w; x++) {
        u32 t, tx, ty;
        if (k == 0 && (full || (wr ? x >= wx : x < wx))) {
            int ww = w == 320 ? 64 : 32;
            u32 wn = (vdp.reg[3] & (w == 320 ? 0x3c : 0x3e)) << 10;
            t = vdp.vram[((wn >> 1) + (y >> 3) * ww + (x >> 3)) & 0x7fff];
            tx = x & 7;
            ty = y & 7;
        } else {
            int vs = vdp.reg[11] & 4 ? vdp.vsram[(x >> 4) * 2 + k] : vdp.vsram[k];
            int px_ = (x - sx) & (pw * 8 - 1), py = (y + vs) & (ph * 8 - 1);
            t = vdp.vram[((nt >> 1) + (py >> 3) * pw + (px_ >> 3)) & 0x7fff];
            tx = px_ & 7;
            ty = py & 7;
        }
        u32 c = tile_px(t, tx, ty);
        px[x] = c ? c | (t >> 13 & 3) << 4 : 0;
        pri[x] = t >> 15;
    }
}
static void sprite_line(int y, int w, u8 *px, u8 *pri) {
    u32 b = (vdp.reg[5] & (w == 320 ? 0x7e : 0x7f)) << 9;
    int i = 0, n = 0, max = w == 320 ? 80 : 64, dots = 0, seen = 0;
    memset(px, 0, w);
    do {
        u16 *s = &vdp.vram[((b >> 1) + i * 4) & 0x7fff];
        int sy = (s[0] & 0x3ff) - 128, h = ((s[1] >> 8 & 3) + 1) * 8, sw = ((s[1] >> 10 & 3) + 1),
            x = (s[3] & 0x1ff) - 128;
        u32 t = s[2];
        if (y >= sy && y < sy + h) {
            if (x == -128) {
                if (seen) break;
            } else
                seen = 1;
            int r = y - sy;
            if (t & 0x1000) r = h - 1 - r;
            for (int c = 0; c < sw * 8 && dots < w; c++, dots++) {
                int cx = t & 0x800 ? sw * 8 - 1 - c : c, X = x + c;
                if (X < 0 || X >= w || px[X]) continue;
                u32 v = tile_px((t & 0xe000) | ((t + (cx >> 3) * (h >> 3) + (r >> 3)) & 0x7ff), cx & 7, r & 7);
                if (v) px[X] = v | (t >> 13 & 3) << 4, pri[X] = t >> 15;
            }
        }
        i = s[1] & 0x7f;
    } while (i && ++n < max);
}
static u16 md565(u32 c) {
    u32 r = c >> 1 & 7, g = c >> 5 & 7, b = c >> 9 & 7;
    return (u16)((r << 2 | r >> 1) << 11 | (g << 3 | g) << 5 | (b << 2 | b >> 1));
}
static u16 x565(u32 c) { return (u16)((c & 31) << 11 | (c >> 5 & 31) << 6 | (c >> 9 & 1) << 5 | (c >> 10 & 31)); }
// The whole picture the plain way, dot by dot. Only for tests: md.c and the graphics chip are compared with it.
void render_frame(u16 *out, int pitch) {
    int w = vdp.reg[12] & 1 ? 320 : 256;
    const u8 *fb = fbuf[vdp32[5] & 1];
    int mode = regs32[0] & 1 ? vdp32[0] & 3 : 0, inv = vdp32[0] >> 7 & 1;
    if (mode == 3) rle_draw(fb);
    for (int y = 0; y < 224; y++, out += pitch) {
        u8 A[320], B[320], S[320], pa[320], pb[320], ps[320] = {0};
        u32 bg = vdp.reg[7] & 63;
        int on = vdp.reg[1] & 0x40;
        if (on) {
            plane_line(1, y, w, B, pb);
            plane_line(0, y, w, A, pa);
            sprite_line(y, w, S, ps);
        }
        u32 l = (fb[y * 2] << 8 | fb[y * 2 + 1]) * 2;
        for (int x = 0; x < 320; x++) {
            u32 c = 0;
            if (on && x < w)
                c = ps[x] && S[x]   ? S[x]
                    : pa[x] && A[x] ? A[x]
                    : pb[x] && B[x] ? B[x]
                    : S[x]          ? S[x]
                    : A[x]          ? A[x]
                                    : B[x];
            u16 v = md565(vdp.cram[c ? c : bg]);
            if (mode == 1) {
                u32 a = l + x + (vdp32[1] & 1);
                u32 p = pal32[fb[a & 0x1ffff]];
                int hi = (p >> 15) ^ inv;
                if (hi || !c) v = x565(p);
            } else if (mode == 2) {
                u32 q_ = (l + x * 2) & 0x1fffe, p = fb[q_] << 8 | fb[q_ + 1];
                int hi = (p >> 15) ^ inv;
                if (hi || !c) v = x565(p);
            } else if (mode == 3) {
                u32 p = pal32[rle_pic[y * 512 + x]];
                int hi = (p >> 15) ^ inv;
                if (hi || !c) v = x565(p);
            }
            out[x] = v;
        }
    }
}

int md_check(void) { // the fast layer against the plain one: how many dots differ
    int bad = 0;
    md_sync();
    if (md_dirty | md_moved) md_draw();
    md_dirty = 0;
    if ((vdp.reg[12] & 0x81) != 0x81 && !(vdp.reg[12] & 1)) return -1;
    for (int y = 0; y < 224; y++) {
        u8 A[320], B[320], S[320], pa[320], pb[320], ps[320] = {0};
        int on = vdp.reg[1] & 0x40;
        if (on) {
            plane_line(1, y, 320, B, pb);
            plane_line(0, y, 320, A, pa);
            sprite_line(y, 320, S, ps);
        }
        for (int x = 0; x < 320; x++) {
            u32 c = 0;
            if (on)
                c = ps[x] && S[x]   ? S[x]
                    : pa[x] && A[x] ? A[x]
                    : pb[x] && B[x] ? B[x]
                    : S[x]          ? S[x]
                    : A[x]          ? A[x]
                                    : B[x];
            if (c != md_pic[y * 512 + x]) bad++;
        }
    }
    return bad;
}

int ge_check(int *cut) { // what the graphics chip would put together against the plain picture
    static Pals p;
    static u16 want[320 * 224];
    int k = make_pals(&p), mode = regs32[0] & 1 ? vdp32[0] & 3 : 0, bad = 0;
    const u8 *fb = fbuf[vdp32[5] & 1];
    render_frame(want, 320);
    md_sync();
    if (md_dirty | md_moved) md_draw();
    md_dirty = 0;
    *cut = mode == 1 && black_bars(fb);
    if (mode == 2) return -1;
    for (int y = 0; y < 224; y++) {
        u32 l = (fb[y * 2] << 8 | fb[y * 2 + 1]) * 2 + (vdp32[1] & 1);
        for (int x = 0; x < 320; x++) {
            u32 c = p.back, q = mode == 3 ? rle_pic[y * 512 + x] : fb[(l + x) & 0x1ffff], m = md_pic[y * 512 + x];
            if (mode && k & 2) c = p.all[q];
            if (vdp.reg[1] & 0x40 && p.md[m] & 0x8000) c = p.md[m];
            if (mode && k & 1 && p.high[q] & 0x8000) c = p.high[q];
            u32 w = want[y * 320 + x];
            if (abs((int)(c & 31) - (int)(w >> 11)) > 1 || abs((int)(c >> 5 & 31) - (int)(w >> 6 & 31)) > 1 ||
                abs((int)(c >> 10 & 31) - (int)(w & 31)) > 1)
                bad++;
        }
    }
    return bad;
}
