// PC harness: runs the port with scripted pads, saves pictures and memories.
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include "hw.h"
#include "sound.h"
#include "md.h"
#include "extra.h"
#include "poly.h"
#include "geo.h"
#include "style.h"
#include <math.h>
void on_flip(void) {}
void machine_start(const u8 *, u32);
static struct {
    int from, to, id;
} ev[256];
static int nev, shots[256], ns, last;
static u16 pic[320 * 224];
static const char *ramlog;
static FILE *rl;
static const u8 key[12] = {
    4, 5, 7, 7, 0,  1,
    2, 3, 6, 9, 10, 9}; // libretro pad number -> pad bit (B Y select start up down left right A X L R)
static int bit(int id) {
    switch (id) {
    case 0: return 4;
    case 1: return 6;
    case 2: return 11;
    case 3: return 7;
    case 4: return 0;
    case 5: return 1;
    case 6: return 2;
    case 7: return 3;
    case 8: return 5;
    case 9: return 9;
    case 10: return 10;
    case 11: return 8;
    }
    return 12;
}
static void shot(int n) {
    char s[64];
    sprintf(s, "p%05d.ppm", n);
    render_frame(pic, 320);
    FILE *f = fopen(s, "wb");
    fprintf(f, "P6 320 224 255\n");
    for (int i = 0; i < 320 * 224; i++) {
        u32 c = pic[i];
        fputc((c >> 11) * 255 / 31, f);
        fputc((c >> 5 & 63) * 255 / 63, f);
        fputc((c & 31) * 255 / 31, f);
    }
    fclose(f);
}
// The PSP's way of making the picture, dot by dot: sky, shapes, words. (W x H; the 224 lines whole or the 192 between
// the bars.)
static void tri(float *o, int W, int H, const PVtx *a, const PVtx *b, const PVtx *c) {
    float A = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    if (A == 0) return;
    if (A < 0) {
        const PVtx *t = b;
        b = c;
        c = t;
    }
    int y0 = (int)fmaxf(0, floorf(fminf(a->y, fminf(b->y, c->y)))),
        y1 = (int)fminf(H - 1, ceilf(fmaxf(a->y, fmaxf(b->y, c->y)))),
        x0 = (int)fmaxf(0, floorf(fminf(a->x, fminf(b->x, c->x)))),
        x1 = (int)fminf(W - 1, ceilf(fmaxf(a->x, fmaxf(b->x, c->x))));
    const PVtx *e[4] = {a, b, c, a};
    float al = (a->c >> 24) / 255.f;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            int in = 1;
            for (int i = 0; i < 3 && in; i++) {
                float dx = e[i + 1]->x - e[i]->x, dy = e[i + 1]->y - e[i]->y,
                      w = dx * (y + .5f - e[i]->y) - dy * (x + .5f - e[i]->x);
                if (w < 0 || w == 0 && !(dy < 0 || dy == 0 && dx > 0)) in = 0;
            }
            if (in)
                for (int k = 0; k < 3; k++) {
                    float *d = &o[(y * W + x) * 3 + k];
                    *d += ((a->c >> 8 * k & 255) - *d) * al;
                }
        }
}
static int nfans;
static float ge_t = 1;
static void tri_smooth(float *o, int W, int H, const PVtx *a) {
    float d0 = (a[1].x - a[0].x) * (a[2].y - a[0].y) - (a[1].y - a[0].y) * (a[2].x - a[0].x);
    if (d0 == 0) return;
    float x0 = fminf(a[0].x, fminf(a[1].x, a[2].x)), x1 = fmaxf(a[0].x, fmaxf(a[1].x, a[2].x)),
          y0 = fminf(a[0].y, fminf(a[1].y, a[2].y)), y1 = fmaxf(a[0].y, fmaxf(a[1].y, a[2].y));
    for (int y = y0 < 0 ? 0 : (int)y0; y < H && y <= y1; y++)
        for (int x = x0 < 0 ? 0 : (int)x0; x < W && x <= x1; x++) {
            float X = x + .5f, Y = y + .5f,
                  u = ((X - a[0].x) * (a[2].y - a[0].y) - (Y - a[0].y) * (a[2].x - a[0].x)) / d0,
                  v = ((a[1].x - a[0].x) * (Y - a[0].y) - (a[1].y - a[0].y) * (X - a[0].x)) / d0;
            if (u < 0 || v < 0 || u + v >= 1) continue;
            for (int k = 0; k < 3; k++)
                o[(y * W + x) * 3 + k] =
                    (a[0].c >> 8 * k & 255) * (1 - u - v) + (a[1].c >> 8 * k & 255) * u + (a[2].c >> 8 * k & 255) * v;
        }
}
static void tri_lit(float *o, int W, int H, const PVtx *a, int mul) {
    float d0 = (a[1].x - a[0].x) * (a[2].y - a[0].y) - (a[1].y - a[0].y) * (a[2].x - a[0].x);
    if (d0 == 0) return;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float X = x + .5f, Y = y + .5f,
                  u = ((X - a[0].x) * (a[2].y - a[0].y) - (Y - a[0].y) * (a[2].x - a[0].x)) / d0,
                  v = ((a[1].x - a[0].x) * (Y - a[0].y) - (a[1].y - a[0].y) * (X - a[0].x)) / d0;
            if (u < 0 || v < 0 || u + v >= 1) continue;
            for (int k = 0; k < 3; k++) {
                float *d = &o[(y * W + x) * 3 + k], c = (a[0].c >> 8 * k & 255) * (1 - u - v) +
                                                        (a[1].c >> 8 * k & 255) * u + (a[2].c >> 8 * k & 255) * v;
                if (!mul) *d += c;
                for (int i = 0; i < mul; i++) *d += *d * c / 255;
                if (*d > 255) *d = 255;
            }
        }
}
static void lits(float *o, int W, int H, int *k, int b) {
    for (; *k < geo_nl && geo_lit[*k].b >= b; ++*k)
        for (int i = 0; i < geo_lit[*k].n; i += 3) tri_lit(o, W, H, geo_lv + geo_lit[*k].v + i, geo_lit[*k].mul);
}
static const u32 *paint(int inv) { // the 256 colours for geo_build
    static u32 p[256];
    for (int i = 0; i < 256; i++) {
        u32 c = hour_solid(pal32[i]);
        p[i] = (c >> 15 ^ inv) & 1
                   ? (c & 31) * 255 / 31 | ((c >> 5 & 31) * 255 / 31) << 8 | ((c >> 10 & 31) * 255 / 31) << 16 | 1 << 24
                   : 0;
    }
    return p;
}
void soft_ge(float *o, int W, int H) {
    static Pals p;
    static PVtx v[POLY_VTX];
    static u8 len[POLY_MAX];
    int fbn = vdp32[5] & 1;
    const u8 *fb = fbuf[fbn];
    make_pals(&p);
    int inv = vdp32[0] >> 7 & 1;
    md_sync();
    if (!sky_ready()) {
        if (md_dirty | md_moved) md_draw();
        md_dirty = 0;
    }
#define RGB(d, c) d[0] = ((c) & 31) * 255 / 31, d[1] = ((c) >> 5 & 31) * 255 / 31, d[2] = ((c) >> 10 & 31) * 255 / 31
    float sx0 = sky_between(ge_t);
    int sky = sky_ready();
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float *d = &o[(y * W + x) * 3];
            int Y = 16 + y * 192 / H, u = (int)floorf((x + .5f) * 320 / W - sx0) & 1023;
            u32 c = p.md[sky ? sky_pic[u >> 9][Y * 512 + (u & 511)] : md_pic[Y * 512 + x * 320 / W]];
            if (!(c & 0x8000)) c = p.back;
            c = hour_sky(c);
            RGB(d, c);
        }
    if (geo_ready()) {
        GView gv = {W / 320.f, H / 192.f, W, H, 16};
        geo_build(ge_t, &gv, paint(inv));
        int k = 0;
        for (int i = 0; i <= geo_nf; i++) {
            int b = i < geo_nf ? GEO_BUCKET - 1 - (geo_key[geo_order[i]] & 0xfff) : -1;
            lits(o, W, H, &k, b + 1); // (what lies further than this one's distance)
            if (i == geo_nf) break;
            GFan *g = &geo_fan[geo_order[i]];
            PVtx *a = geo_v + g->v;
            int strip = (g->n >> 16 & 7) == 4;
            for (int j = 2; j < (g->n & 0xffff); j++) {
                PVtx t[3] = {a[strip ? j - 2 : 0], a[j - 1], a[j]};
                if (t[0].c == t[1].c && t[0].c == t[2].c)
                    tri(o, W, H, t, t + 1, t + 2);
                else
                    tri_smooth(o, W, H, t);
            }
        }
    }
    int n = poly_build(fbn, v, len, W / 320.f, H / 192.f, 16, H, inv, ge_t);
    PVtx *q = v;
    for (int i = 0; i < n; q += len[i++])
        for (int j = 2; j < len[i]; j++) tri(o, W, H, q, q + j - 1, q + j);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float *d = &o[(y * W + x) * 3];
            int Y = 16 + y * 192 / H;
            u32 l = (fb[Y * 2] << 8 | fb[Y * 2 + 1]) * 2, c = p.high[fb[(l + x * 320 / W) & 0x1ffff]];
            if (c & 0x8000) RGB(d, c);
        }
    if (game_paused()) {
        panel_make(0);
        int X = (W - PANEL_W * W / 320) / 2, Y = 30 * H / 192;
        for (int y = 0; y < PANEL_H * H / 192; y++)
            for (int x = 0; x < PANEL_W * W / 320; x++) {
                float *d = &o[((y + Y) * W + x + X) * 3];
                u32 c = panel_pal[panel_pic[y * 192 / H * 256 + x * 320 / W]];
                if (c) d[0] = c & 255, d[1] = c >> 8 & 255, d[2] = c >> 16 & 255;
            }
    }
    nfans = n;
}
static void ge_shot(int n, int W, int H) {
    ge_t = getenv("SMOOTH") && geo_joined() && geo_step() < 3 ? (geo_step() + 1) / 3.f : 1;
    static float o[480 * 272 * 3];
    char s[64];
    sprintf(s, "g%05d.ppm", n);
    soft_ge(o, W, H);
    FILE *f = fopen(s, "wb");
    fprintf(f, "P6 %d %d 255\n", W, H);
    for (int i = 0; i < W * H * 3; i++) fputc((int)(o[i] + .5f), f);
    fclose(f);
    printf("frame %d: %d flat shapes, %d solid, %d corners\n", n, poly_count(vdp32[5] & 1), geo_nf, geo_nv);
}
void line_new(void *p) { // (what the PSP leaves in such a line is not what was there)
#if SIM == 1             // (a PC)
    memset(p, 0xaa, 64);
#else
    *(volatile u32 *)p = 0xaaaaaaaa;
#endif
}
static unsigned rs[2];
static int hold[2], cur[2], mode_, rnd_on;
static unsigned rnd(int p) {
    rs[p] ^= rs[p] << 13;
    rs[p] ^= rs[p] >> 17;
    rs[p] ^= rs[p] << 5;
    return rs[p];
}
static void randin(int f) {
    for (int p = 0; p < 2; p++) {
        if (hold[p]-- > 0) continue;
        unsigned r = rnd(p);
        int ph = (f / 1500 + mode_) % 5;
        cur[p] = 0;
        if (ph == 0 || ph == 1 && f < 9000) {
            hold[p] = 5 + r % 25;
            if (r & 0x100) cur[p] = 1 << ((int[]){3, 4, 5, 6, 7, 0, 1, 3, 8, 9}[(r >> 10) % 10]);
            if (!(r & 0x7000000)) cur[p] = 8;
        } else {
            hold[p] = 6 + r % 50;
            cur[p] = 1;
            if (r & 0x100)
                cur[p] |= 1 << 6;
            else if (r & 0x200)
                cur[p] |= 1 << 7;
            if (!(r & 0x3c00)) cur[p] ^= 1 << (r >> 16) % 12, hold[p] = 5;
            if (ph == 4 && !(r & 0x1f0000)) cur[p] = 8, hold[p] = 4;
        }
    }
}
void on_pads(void) {
    int f = (int)frames;
    pad[0] = pad[1] = 0;
    for (int i = 0; i < nev; i++)
        if (f >= ev[i].from && f < ev[i].to) pad[0] |= 1 << bit(ev[i].id);
    {
        static int lf = -1, lw;
        if (lf < 0) {
            char *e = getenv("LEAVE");
            lf = 0;
            if (e) sscanf(e, "%d:%d", &lf, &lw);
        }
        if (lf && f == lf) {
            printf("paused %d\n", game_paused());
            game_leave(lw);
        }
    }
    if (rnd_on) {
        randin(f);
        for (int p = 0; p < 2; p++)
            for (int i = 0; i < 12; i++)
                if (cur[p] >> i & 1) pad[p] |= 1 << bit(i);
    }
    {
        static int lv = -1, n[3];
        if (lv < 0) lv = getenv("LV") != 0;
        if (lv && game_paused() && !(rand() % 40)) {
            int w = 1 + rand() % 2;
            game_leave(w);
            printf("leave %d at %d (%d)\n", w, f, ++n[w]);
        }
    }
    pad[0] = leave_pad(pad[0]);
}
static FILE *wav;
static int wavn;
void on_vblank(void) {
    int f = (int)frames;
    for (int i = 0; i < ns; i++)
        if (shots[i] == f) {
            if (poly_ge && poly_count(vdp32[5] & 1) >= 0)
                ge_shot(f, getenv("LOW") ? 320 : 480, getenv("LOW") ? 192 : 272);
            else
                shot(f);
        }
    {
        static int sf = -2, sn;
        if (sf == -2) sf = getenv("SIMF") ? atoi(getenv("SIMF")) : -1, sn = getenv("SIMN") ? atoi(getenv("SIMN")) : 60;
        if (sf >= 0 && (f == sf || f == sf + sn)) syscall(SYS_getppid);
    }
    if (getenv("MDCHK") && f % atoi(getenv("MDCHK")) == 0) {
        int md_check(void);
        static int n, w;
        int b = md_check();
        n++;
        if (b) {
            if (w++ < 12) printf("frame %d: %d dots of the layer differ\n", f, b);
        }
        if (f + 50 >= last) printf("layer checks %d wrong %d\n", n, w);
    }
    { // always, with or without a file: the game waits for the sound's processor
        static s16 b[2048 * 2];
        static double acc;
        acc += SND_RATE / 59.9228;
        int n = (int)acc;
        acc -= n;
        sound_render(b, n);
        if (wav) fwrite(b, 4, n, wav), wavn += n;
    }
    {
        static int dr = -1, np, nm;
        if (dr < 0) dr = getenv("DRAW") != 0;
        if (dr && poly_ge == 2 && geo_ready() && poly_count(vdp32[5] & 1) >= 0) {
            static PVtx v[POLY_VTX];
            static u8 len[POLY_MAX];
            GView g = {3, 512 / 192.f, 960, 512, 16};
            md_sync();
            scr_dirty = 0;
            if (geo_step() < 3) {
                float t = geo_joined() ? (geo_step() + 1) / 3.f : 1;
                geo_build(t, &g, paint(0));
                poly_build(vdp32[5] & 1, v, len, g.sx, g.sy, 16, 512, 0, t);
                sky_ready();
                sky_between(t);
                np++;
            }
        } else if (dr) {
            md_sync();
            if (md_dirty | md_moved) {
                md_draw();
                nm++;
            }
            if (scr_dirty) np++;
            md_dirty = scr_dirty = 0;
            if (f >= last) printf("pictures %d, layers %d\n", np, nm);
        }
    }
    if (getenv("MARKCHK")) { // whatever is in the frame buffers must lie in marked pieces
        static int n, bad, set;
        for (int b = 0; b < 2; b++)
            for (int i = 0x4000; i < 0x20000; i++) {
                int m = fb_mark[b][i >> 9] >> (i >> 5 & 15) & 1;
                if (!(i & 31)) set += m;
                if (fbuf[b][i] && !m) bad++;
            }
        n++;
        if (f >= last) printf("marks: %d fields, %d bytes outside, %.0f pieces of 3584 marked\n", n, bad, set / 2. / n);
    }
    if (getenv("GECHK") && f % atoi(getenv("GECHK")) == 0) {
        int ge_check(int *);
        static int n, w, u, cuts;
        int cut, b = ge_check(&cut);
        n++;
        if (b < 0)
            u++;
        else if (b) {
            if (w++ < 8) printf("frame %d: %d dots of the picture differ\n", f, b);
        }
        cuts += cut;
        if (getenv("GEV")) printf("%d cut %d\n", f, cut);
        if (f + atoi(getenv("GECHK")) >= last)
            printf("picture checks %d wrong %d other modes %d with bars %d\n", n, w, u, cuts);
    }
    if (getenv("ROWS")) {
        static u8 o[512 * 224];
        static int acc, k;
        static u16 ov[0x8000];
        int r = 0, w = 0;
        if (md_dirty | md_moved) md_draw();
        md_dirty = 0;
        for (int y = 0; y < 224; y++)
            if (memcmp(o + y * 512, md_pic + y * 512, 320)) r++;
        for (int i = 0; i < 0x8000; i++)
            if (ov[i] != vdp.vram[i]) w++;
        memcpy(o, md_pic, sizeof o);
        memcpy(ov, vdp.vram, sizeof ov);
        {
            static int nr, nw, nl;
            if (r) nl++, nr += r;
            if (w) nw++;
            if (f % 50 == 0) {
                printf("to %d: %d layers changed, %d rows in all, %d fields with changed words\n", f, nl, nr, nw);
                nl = nr = nw = 0;
            }
        }
        if (r && atoi(getenv("ROWS")) > 1)
            printf("%d: rows %d words %d hs %d v %d,%d regs b%02x plane %02x\n", f, r, w, vdp.reg[11] & 3, vdp.vsram[0],
                   vdp.vsram[1], vdp.reg[11], vdp.reg[16]);
    }
    if (getenv("SCN")) {
        static u32 o;
        u32 h = m32(ram68, 2);
        if (h != o)
            printf("%d: scene %06x -> %06x c87e %04x c8c4 %04x c8a8 %04x fda8 %04x a024 %04x a018 %04x\n", f, o, h,
                   m16(ram68, 0xc87e), m16(ram68, 0xc8c4), m16(ram68, 0xc8a8), m16(ram68, 0xfda8), m16(ram68, 0xa024),
                   m16(ram68, 0xa018));
        o = h;
        {
            static u32 q;
            u32 z = m16(ram68, 0xc87e) << 16 | m16(ram68, 0xc8c4);
            if (getenv("SCN")[0] == '2' && (z >> 16 == 0x10 || q >> 16 == 0x10) && z != q)
                printf("%d: c87e/c8c4 %08x a510 %02x\n", f, z, m8(ram68, 0xa510));
            q = z;
        }
    }
    if (getenv("SKY2") && f > 2300 && f < 2380) {
        static int o;
        int h = vdp.vram[((vdp.reg[13] & 0x3f) << 9) + 1];
        printf("%d fs %d h %d%s step %d\n", f, vdp32[5] & 1, h, h != o ? " *" : "", geo_step());
        o = h;
    }
    if (getenv("SKY") && f % 10 == 0) {
        int na = 0, nb = 0, ns = 0;
        static u8 k1[512 * 224];
        md_sync();
        u16 h0 = vdp.vram[(vdp.reg[13] & 0x3f) << 9], h1 = vdp.vram[((vdp.reg[13] & 0x3f) << 9) + 1];
        for (int i = 0; i < 128 * 32; i++) {
            if (vdp.vram[(((vdp.reg[2] & 0x38) << 10) >> 1) + i] & 0x7ff) na++;
            if (vdp.vram[(((vdp.reg[4] & 7) << 13) >> 1) + i] & 0x7ff) nb++;
        }
        for (int i = 0; i < 80; i++)
            if (vdp.vram[(((vdp.reg[5] & 0x7e) << 9) >> 1) + i * 4]) ns++;
        printf("SKY %d A %d B %d spr %d hA %d hB %d vA %d vB %d win %02x %02x regs11 %02x 16 %02x\n", f, na, nb, ns, h0,
               h1, vdp.vsram[0], vdp.vsram[1], vdp.reg[17], vdp.reg[18], vdp.reg[11], vdp.reg[16]);
    }
    if (getenv("FBDUMP") && f == atoi(getenv("FBDUMP"))) {
        FILE *o = fopen("fb.bin", "wb");
        fwrite(fbuf[vdp32[5] & 1], 1, 0x20000, o);
        fwrite(pal32, 2, 256, o);
        fwrite(vdp.vram, 2, 0x8000, o);
        fwrite(vdp.cram, 2, 64, o);
        md_sync();
        md_draw();
        fwrite(md_pic, 1, sizeof md_pic, o);
        fclose(o);
        printf("fb: mode %d pri %d\n", vdp32[0] & 3, vdp32[0] >> 7 & 1);
    }
#ifdef VR_DEBUG
    if (getenv("GDUMP") && f == atoi(getenv("GDUMP"))) {
        void geo_dump(void);
        geo_dump();
    }
#endif
    if (getenv("REPLAY") && f == atoi(getenv("REPLAY"))) {
        p8(ram68, 0xc80e, m8(ram68, 0xc80e) | 8);
        p16(ram68, 0xc87e, 0);
        p16(ram68, 0xc8c4, 0);
        p32(ram68, 2, 0x884a3e);
    }
    if (rl) fwrite(ram68, 1, 0x10000, rl);
    if (f >= last) {
        if (getenv("MD")) {
            FILE *o = fopen("x_ram.bin", "wb");
            fwrite(ram68, 1, 0x10000, o);
            fwrite(sdram, 1, 0x40000, o);
            fclose(o);
        }
        if (getenv("VEC")) printf("vector loops: %s\n", geo_vec == 2 ? "in use" : geo_vec ? "never tried" : "not used");
        printf("ran %d frames\n", f);
        exit(0);
    }
}
int main(int c, char **v) {
    last = atoi(v[2]);
    for (int i = 3; i < c; i++) {
        if (!strcmp(v[i], "-k"))
            sscanf(v[++i], "%d:%d:%d", &ev[nev].from, &ev[nev].to, &ev[nev].id), nev++;
        else if (!strcmp(v[i], "-s"))
            shots[ns++] = atoi(v[++i]);
    }
    if (getenv("RND")) {
        int e = atoi(getenv("RND"));
        rnd_on = 1;
        rs[0] = e * 7919 + 1;
        rs[1] = e * 104729 + 3;
        mode_ = e % 5;
    }

#ifdef VR_DEBUG
    {
        void sound_mute(int);
        if (getenv("MUTE")) sound_mute(atoi(getenv("MUTE")));
    }
#endif

    if (getenv("SAVE")) strcpy(save_dir, getenv("SAVE"));
    if (getenv("FAR")) geo_far = strtol(getenv("FAR"), 0, 16);
    if (getenv("VEC")) geo_vec = atoi(getenv("VEC"));
    if (getenv("LAMPS")) geo_lamps = 1;
    if (getenv("HOUR")) opt_time = atoi(getenv("HOUR"));
    poly_ge = getenv("GEP") ? atoi(getenv("GEP")) : 0;
    if (getenv("PCM")) wav = fopen(getenv("PCM"), "wb");
    if ((ramlog = getenv("RAMLOG"))) rl = fopen(ramlog, "wb");
    FILE *f = fopen(v[1], "rb");
    static u8 r[0x400000];
    u32 n = fread(r, 1, sizeof r, f);
    fclose(f);
    machine_start(r, n);
}
