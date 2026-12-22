// The Mega Drive's layers, drawn a tile row at a time.
#include "hw.h"
#include "md.h"
u8 md_pic[512 * 224] __attribute__((aligned(64)));
u8 md_dirty = 1, md_moved, scr_dirty = 1, vr_touch[32] = {1};
static u32 gen = 1; // gen: how many times the layer's content has changed

// What the game's screens do is clear their tables and write them again, field after field. Only what is different at
// the end of a field counts: the layer is drawn again (md_dirty) or just the picture is put together again (scr_dirty).
void md_sync(void) {
    static u16 v[0x8000], vs[40], cr[64], pl[256], m[2];
    static u8 rg[19];
    int n = 0;
    u32 hs = (vdp.reg[13] & 0x3f) << 9;
    if (memcmp(v + hs, vdp.vram + hs, 4)) {
        memcpy(v + hs, vdp.vram + hs, 4);
        if (vdp.reg[11] & 3) n = 1;
        md_moved = scr_dirty = 1;
    } // (all of a layer to the side: the usual thing in a race)
    for (int p = 0; p < 32; p++)
        if (vr_touch[p]) {
            vr_touch[p] = 0;
            if (memcmp(v + p * 0x400, vdp.vram + p * 0x400, 0x800)) {
                memcpy(v + p * 0x400, vdp.vram + p * 0x400, 0x800);
                n = 1;
            }
        }
    if (memcmp(vs, vdp.vsram, 80)) {
        memcpy(vs, vdp.vsram, 80);
        n = 1;
    }
    u8 o7 = rg[7];
    rg[7] = vdp.reg[7];
    rg[15] = vdp.reg[15];
    if (o7 != rg[7]) scr_dirty = 1;
    if (memcmp(rg, vdp.reg, 19)) {
        memcpy(rg, vdp.reg, 19);
        n = 1;
    }
    if (memcmp(cr, vdp.cram, 128)) {
        memcpy(cr, vdp.cram, 128);
        scr_dirty = 1;
    }
    if (memcmp(pl, pal32, 512)) {
        memcpy(pl, pal32, 512);
        scr_dirty = 1;
    }
    if (m[0] != vdp32[0] || m[1] != vdp32[1]) {
        m[0] = vdp32[0];
        m[1] = vdp32[1];
        scr_dirty = 1;
    }
    if (n) scr_dirty = md_dirty = 1, gen++;
}

// The eight dots of a pattern's row, four bits each.
INL u32 row(u32 t, u32 y) {
    const u16 *p = &vdp.vram[((t & 0x7ff) * 16 + y * 2) & 0x7fff];
    return (u32)p[0] << 16 | p[1];
}
// Eight dots of a pattern row over what is there; `c` is the palette line (0x00 0x10 0x20 0x30).
INL void dots(u8 *o, u32 w, u32 c, int flip) {
    u32 d;
    if (flip) {
        if ((d = w & 15)) o[0] = d | c;
        if ((d = w >> 4 & 15)) o[1] = d | c;
        if ((d = w >> 8 & 15)) o[2] = d | c;
        if ((d = w >> 12 & 15)) o[3] = d | c;
        if ((d = w >> 16 & 15)) o[4] = d | c;
        if ((d = w >> 20 & 15)) o[5] = d | c;
        if ((d = w >> 24 & 15)) o[6] = d | c;
        if ((d = w >> 28)) o[7] = d | c;
    } else {
        if ((d = w >> 28)) o[0] = d | c;
        if ((d = w >> 24 & 15)) o[1] = d | c;
        if ((d = w >> 20 & 15)) o[2] = d | c;
        if ((d = w >> 16 & 15)) o[3] = d | c;
        if ((d = w >> 12 & 15)) o[4] = d | c;
        if ((d = w >> 8 & 15)) o[5] = d | c;
        if ((d = w >> 4 & 15)) o[6] = d | c;
        if ((d = w & 15)) o[7] = d | c;
    }
}
static u8 linebuf[16 + 320 + 16 + 64];
#define LB (linebuf + 16)

// Tiles x0..x1 (dots, multiples of 8 but for the scroll) of a plane line; `want` is the priority drawn, and the return
// says whether the other one was met.
static int plane(int k, int y, int x0, int x1, int want) {
    static const u8 sz[4] = {5, 6, 6, 7};
    u32 pw = sz[vdp.reg[16] & 3], ph = sz[vdp.reg[16] >> 4 & 3], wm = (1u << pw) - 1;
    u32 nt = (k ? (vdp.reg[4] & 7) << 13 : (vdp.reg[2] & 0x38) << 10) >> 1, hs = ((vdp.reg[13] & 0x3f) << 10) >> 1;
    int hm = vdp.reg[11] & 3, other = 0;
    hs += hm == 0 ? 0 : hm == 1 ? (y & 7) * 2 : hm == 2 ? (y & ~7) * 2 : y * 2;
    u32 sx = (u32)(x0 - (vdp.vram[(hs + k) & 0x7fff] & 0x3ff)), col = sx >> 3;
    u8 *o = LB + x0 - (sx & 7);
    int cell = vdp.reg[11] & 4;
    for (int x = x0 - (int)(sx & 7); x < x1; x += 8, o += 8, col++) {
        u32 vs = vdp.vsram[cell ? ((x < 0 ? 0 : x) >> 4) * 2 + k : k], py = (y + vs) & ((8u << ph) - 1),
            t = vdp.vram[(nt + ((py >> 3) << pw) + (col & wm)) & 0x7fff];
        if ((int)(t >> 15) != want) {
            other = 1;
            continue;
        }
        u32 w = row(t, t & 0x1000 ? 7 - (py & 7) : py & 7);
        if (w) dots(o, w, t >> 9 & 0x30, t & 0x800);
    }
    return other;
}
// The same for the window, which stands in for plane A where it lies.
static int window(int y, int x0, int x1, int want) {
    int other = 0;
    u32 wn = ((vdp.reg[3] & 0x3c) << 10) >> 1;
    for (int x = x0; x < x1; x += 8) {
        u32 t = vdp.vram[(wn + (y >> 3) * 64 + (x >> 3)) & 0x7fff];
        if ((int)(t >> 15) != want) {
            other = 1;
            continue;
        }
        u32 w = row(t, t & 0x1000 ? 7 - (y & 7) : y & 7);
        if (w) dots(LB + x, w, t >> 9 & 0x30, t & 0x800);
    }
    return other;
}
static int plane_a(int y, int want) { // plane A with the window's part taken out
    int wx = (vdp.reg[17] & 31) * 16, wy = (vdp.reg[18] & 31) * 8;
    if (wx > 320) wx = 320;
    if (vdp.reg[18] & 0x80 ? y >= wy : y < wy) return window(y, 0, 320, want);
    if (vdp.reg[17] & 0x80) {
        int r = wx < 320 ? window(y, wx, 320, want) : 0;
        if (wx) {
            u8 keep[8];
            memcpy(keep, LB + wx, 8);
            r |= plane(0, y, 0, wx, want);
            memcpy(LB + wx, keep, 8);
        }
        return r;
    }
    int r = wx ? window(y, 0, wx, want) : 0;
    if (wx < 320) {
        u8 keep[8];
        memcpy(keep, LB + wx - 8, 8);
        r |= plane(0, y, wx, 320, want);
        if (wx) memcpy(LB + wx - 8, keep, 8);
    }
    return r;
}

// The sprites' list, by line.
static u8 spl[224][20], spn[224];
static struct {
    s16 x, y;
    u16 t;
    u8 h, w;
} spr[80];
// Which sprites touch which line, from the sprite table.
static void sprite_list(void) {
    u32 b = ((vdp.reg[5] & 0x7e) << 9) >> 1;
    int i = 0, n = 0;
    memset(spn, 0, sizeof spn);
    do {
        const u16 *s = &vdp.vram[(b + i * 4) & 0x7fff];
        int y = (s[0] & 0x3ff) - 128, h = ((s[1] >> 8 & 3) + 1) * 8;
        spr[n].y = y;
        spr[n].h = h;
        spr[n].w = (s[1] >> 10 & 3) + 1;
        spr[n].t = s[2];
        spr[n].x = (s[3] & 0x1ff) - 128;
        for (int l = y < 0 ? 0 : y; l < y + h && l < 224; l++)
            if (spn[l] < 20) spl[l][spn[l]++] = n;
        i = s[1] & 0x7f;
        n++;
    } while (i && n < 80);
}
static u8 spbuf[320 + 64 + 64];
static int sprites(int y) { // into spbuf (0x40: over the planes); returns bit 0 / 1: some under / over
    int n = spn[y], any = 0;
    if (!n) return 0;
    int k, tiles = 0, seen = 0;
    memset(spbuf, 0, sizeof spbuf);
    for (k = 0; k < n; k++) {
        int q = spl[y][k];
        if (spr[q].x == -128) {
            if (seen) break;
        } else
            seen = 1;
        tiles += spr[q].w;
    } // x 0 hides the rest
    n = k;
    if (tiles > 40) {
        tiles = 0;
        for (k = 0; k < n; k++) {
            tiles += spr[spl[y][k]].w;
            if (tiles > 40) {
                k++;
                break;
            }
        }
        n = k;
    }
    while (n--) { // the first sprite of the list ends on top
        int q = spl[y][n], x = spr[q].x, r = y - spr[q].y, w = spr[q].w;
        u32 t = spr[q].t;
        if (x <= -32 || x >= 320) continue;
        if (t & 0x1000) r = spr[q].h - 1 - r;
        u32 c = (t >> 9 & 0x30) | (t >> 9 & 0x40);
        int got = 0;
        for (int i = 0; i < w; i++) {
            u32 col = t & 0x800 ? w - 1 - i : i, v = row((t + col * (spr[q].h >> 3) + (r >> 3)) & 0x7ff, r & 7);
            if (v) {
                got = 1;
                dots(spbuf + 64 + x + i * 8, v, c, t & 0x800);
            }
        }
        if (got) any |= t & 0x8000 ? 2 : 1;
    }
    return any;
}
static void put_sprites(int over) {
    for (int x = 0; x < 320; x++) {
        u32 v = spbuf[64 + x];
        if (v && (int)(v >> 6) == over) LB[x] = v & 63;
    }
}

// The races' sky: only plane B is there, one picture 1024 dots wide that slides sideways. Drawn whole, once, it needs
// no more work.
u8 sky_pic[2][512 * 224] __attribute__((aligned(64)));
int sky_ready(void) { // (after md_sync; true: sky_pic and sky_x are the whole layer)
    static u32 known;
    static int ok;
    if (known == gen) return ok;
    known = gen;
    ok = 0;
    if (!(vdp.reg[1] & 0x40) || vdp.reg[11] & 7 || (vdp.reg[16] & 0x33) != 3 || vdp.reg[17] || vdp.reg[18]) return 0;
    const u16 *A = &vdp.vram[((vdp.reg[2] & 0x38) << 10) >> 1], *S = &vdp.vram[((vdp.reg[5] & 0x7e) << 9) >> 1];
    int any = S[0] | (S[1] & 0x7f);
    for (int i = 0; i < 16; i++) any |= vdp.vram[i];
    for (int i = 0; i < 128 * 32; i++) any |= A[i] & 0x7ff;
    if (any) return 0;
    u32 nt = ((vdp.reg[4] & 7) << 13) >> 1;
    memset(sky_pic, 0, sizeof sky_pic);
    for (int y = 0; y < 224; y++) {
        u32 py = (y + vdp.vsram[1]) & 255;
        for (int c = 0; c < 128; c++) {
            u32 t = vdp.vram[(nt + (py >> 3) * 128 + c) & 0x7fff], w = row(t, t & 0x1000 ? 7 - (py & 7) : py & 7);
            if (w) dots(&sky_pic[c >> 6][y * 512 + (c & 63) * 8], w, t >> 9 & 0x30, t & 0x800);
        }
    }
    return ok = 1;
}
// How far the sky has slid.
int sky_x(void) { return vdp.vram[((vdp.reg[13] & 0x3f) << 9) + 1] & 1023; }

// The layer into md_pic, back to front: colour numbers 0-63, 0 for nothing.
void md_draw(void) {
    md_moved = 0;
    if (!(vdp.reg[1] & 0x40)) {
        memset(md_pic, 0, sizeof md_pic);
        return;
    }
    sprite_list();
    for (int y = 0; y < 224; y++) {
        memset(linebuf, 0, sizeof linebuf);
        int s = sprites(y), hb = plane(1, y, 0, 320, 0), ha = plane_a(y, 0);
        if (s & 1) put_sprites(0);
        if (hb) plane(1, y, 0, 320, 1);
        if (ha) plane_a(y, 1);
        if (s & 2) put_sprites(1);
        memcpy(md_pic + y * 512, LB, 320);
    }
}

// A Mega Drive colour (3 bits each) as the graphics chip wants it.
static u16 c5551(u32 c) {
    u32 r = c >> 1 & 7, g = c >> 5 & 7, b = c >> 9 & 7;
    return (u16)((r << 2 | r >> 1) | (g << 2 | g >> 1) << 5 | (b << 2 | b >> 1) << 10);
}
// The palettes of a picture. Returns bit 0: some of the 32X's colours lie over the layer; bit 1: some lie under it.
int make_pals(Pals *p) {
    int k = 0;
    u32 inv = vdp32[0] & 0x80 ? 0x8000 : 0;
    p->back = c5551(vdp.cram[vdp.reg[7] & 63]);
    for (int i = 0; i < 64; i++) p->md[i] = c5551(vdp.cram[i]) | (i ? 0x8000 : 0);
    for (int i = 0; i < 256; i++) {
        u32 c = pal32[i] ^ inv;
        p->high[i] = (u16)c;
        p->all[i] = (u16)(c | 0x8000);
        k |= c & 0x8000 ? 1 : 2;
    }
    return k;
}
// Whether the 32X's picture has the black bands of the races and the title at its top and bottom.
int black_bars(const u8 *fb) {
    static const u8 at[6] = {1, 8, 15, 208, 215, 222};
    u32 inv = vdp32[0] & 0x80 ? 0x8000 : 0;
    for (int i = 0; i < 6; i++) {
        u32 a = (fb[at[i] * 2] << 8 | fb[at[i] * 2 + 1]) * 2;
        for (int x = 3; x < 320; x += 29)
            if ((pal32[fb[(a + x) & 0x1ffff]] ^ inv) != 0x8000) return 0;
    }
    return 1;
}

u8 rle_pic[512 * 224] __attribute__((aligned(64)));
// The 32X's run-length mode, unpacked into rle_pic.
void rle_draw(const u8 *fb) {
    for (int y = 0; y < 224; y++) {
        u32 a = (fb[y * 2] << 8 | fb[y * 2 + 1]) * 2;
        u8 *o = rle_pic + y * 512, *e = o + 320;
        while (o < e) {
            int n = fb[a & 0x1ffff] + 1, c = fb[(a + 1) & 0x1ffff];
            a += 2;
            if (n > e - o) n = e - o;
            memset(o, c, n);
            o += n;
        }
    }
}
