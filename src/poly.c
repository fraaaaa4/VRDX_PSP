// The hand-written stand-ins for the SH-2 routines that draw (sh_xxxxx; the translated ones stay as gen_xxxxx), the
// races' flat shapes (map, needle, sparks: drawn in screen coordinates by the game), and the fading in of the course.
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include "gen_own.h"
#include "sh2_rt.h"
#include "poly.h"
#include "geo.h"
int poly_ge;
static int on;
typedef struct {
    u8 col, n, fade, half;
    s16 xy[8];
} Poly;
static struct {
    int n, valid;
    Poly p[POLY_MAX];
} list[2];
static u32 pics; // race pictures so far
// Which frame buffer is being drawn in.
INL int back(void) { return fb_w != fbuf[0]; }

#ifdef VR_DEBUG
#include <stdlib.h>
static int nofade(void) {
    static int k = -1;
    if (k < 0) k = getenv("NOFADE") != 0;
    return k;
}
#else
#define nofade() 0
#endif
// ---- the stretches of track that come into the game's list are let in little by little
#define NTAB 256
#define FADE_FIELDS 36
static struct {
    u32 ptr, first, last;
} tab[NTAB];
static int ntab;
static u16 head[256], chain[NTAB]; // tab by address: the first one's number + 1, then the next
INL u32 slot(u32 p) { return (p >> 2 ^ p >> 9 ^ p >> 15) & 255; }
INL int find(u32 p) { // its number; -1: not there
    int k = head[slot(p)];
    while (k && tab[k - 1].ptr != p) k = chain[k - 1];
    return k - 1;
}
void geo_fades(const u32 *p, int n) { // once a picture: all the stretches in it
    int fresh = 0;
    for (int i = 0; i < n; i++) {
        int k = find(p[i]);
        if (k < 0) {
            if (ntab < NTAB)
                k = ntab++;
            else { // (the one not seen for longest makes room)
                k = 0;
                for (int j = 1; j < NTAB; j++)
                    if ((s32)(tab[j].last - tab[k].last) < 0) k = j;
                u16 *q = &head[slot(tab[k].ptr)];
                while (*q != k + 1) q = &chain[*q - 1];
                *q = chain[k];
            }
            u16 *h = &head[slot(p[i])];
            chain[k] = *h;
            *h = k + 1;
            tab[k].ptr = p[i];
            tab[k].last = pics - 2;
        }
        if (tab[k].last != pics - 1 && tab[k].last != pics) {
            tab[k].first = frames;
            fresh++;
        }
        tab[k].last = pics;
    }
    if (fresh * 2 > n)
        for (int k = 0; k < ntab; k++)
            tab[k].first = frames - FADE_FIELDS; // (another scene or another view: all there at once)
}
// How see-through a stretch of the course still is: 0 there, 15 just come into view.
u32 geo_fade(u32 p) {
    if (nofade()) return 0;
    int k = find(p);
    if (k < 0 || tab[k].last != pics) return 0;
    u32 d = frames - tab[k].first;
    return d >= FADE_FIELDS ? 0 : (FADE_FIELDS - 1 - d) * 15 / FADE_FIELDS + 1;
}

int geo_take(SH2 *s);
static int gather[2];
void sh_00eb4(SH2 *s) {
    gather[s->cpu] = poly_ge > 1;
    gen_00eb4(s);
    gather[s->cpu] = 0;
} // the solid part of a race's picture: the master's half...
void sh_00fa8(SH2 *s) {
    gather[s->cpu] = poly_ge > 1;
    gen_00fa8(s);
    gather[s->cpu] = 0;
} // ...and the slave's
void sh_0254c(SH2 *s) { // one model
    if (gather[s->cpu] && geo_take(s) && poly_ge == 2) {
        s->pc = s->pr;
        return;
    }
    s->fade = poly_ge ? geo_fade(s->r[13]) << 4 : 0;
    gen_0254c(s); // (its shapes carry the level in bits 4-7)
}

// ---- the picture's shapes, back to front, where the original cut them into edges for the other processor
void sh_04480(SH2 *s) {
    list[back()].n = 0;
    list[back()].valid = on;
    if (!on) geo_wiped(back());
    gen_04480(s);
} // (a frame buffer is wiped)
// From here on what is drawn is a race's picture (sh_011b4, sh_01924).
static void begin(void) {
    if (poly_ge) {
        on = 1;
        list[back()].n = 0;
        list[back()].valid = 1;
    }
}
static void end(void) {
    on = 0;
    pics++;
    if (poly_ge > 1) geo_done(back());
}
void sh_011b4(SH2 *s) {
    begin();
    gen_011b4(s);
    end();
} // the races
void sh_01924(SH2 *s) {
    begin();
    gen_01924(s);
    end();
} // the demo behind the title
void sh_0350a(SH2 *s) {
#ifdef VR_DEBUG
    {
        static u8 lo[256];
        static int w = -1;
        if (w < 0) w = getenv("LOWB") != 0;
        int b = m16(sdram, (s->r[8] + 2) & 0x3fffe) & 255;
        if (w && !lo[b]) lo[b] = 1, printf("low byte %02x (frame %u)\n", b, frames);
    }
#endif
    if (!on) {
        gen_0350a(s);
        return;
    }
    const u8 *r = sdram + (s->r[8] & 0x3fffe);
    int f = m16(r, 2), n = f & 1 ? 3 : 4, cx = (s16)m16(s->da, 0x70e), cy = (s16)m16(s->da, 0x712);
    s->r[14] = 0xc0000700u;
    s->pr = s->pc = R32(s->r[15]);
    s->r[15] += 4;
    Poly *p = &list[back()].p[list[back()].n];
    int x0 = 9999, x1 = -9999, y0 = 9999, y1 = -9999;
    if (list[back()].n >= POLY_MAX) return;
    for (int i = 0; i < n; i++) {
        int x = (s16)m16(r, 4 + i * 4) + cx, y = cy - (s16)m16(r, 6 + i * 4);
        p->xy[2 * i] = x;
        p->xy[2 * i + 1] = y;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    if (x1 < 0 || x0 > 319 || y1 <= 16 || y0 > 207 || y0 == y1) return;
    p->col = f >> 8;
    p->n = n;
    p->half = f >> 1 & 1;
    p->fade = f >> 4 & 15;
    list[back()].n++;
}
#ifdef VR_DEBUG
int poly_raw(int fb, int i, s16 *xy, int *col, int *half) {
    const Poly *p = &list[fb].p[i];
    memcpy(xy, p->xy, 16);
    *col = p->col;
    *half = p->half;
    return p->n;
}
#endif
static struct {
    int n;
    Poly p[256];
} before; // the flat shapes of the picture before
// The frame buffer on the screen has changed: the flat shapes of the picture before are kept, to move between the
// two.
void poly_flip(int fb) {
    const int o = !fb;
    before.n = list[o].valid && list[o].n <= 256 ? list[o].n : 0;
    memcpy(before.p, list[o].p, before.n * sizeof(Poly));
}
// How many flat shapes the picture in this frame buffer has; -1: it is not a race's picture.
int poly_count(int fb) { return list[fb].valid ? list[fb].n : -1; }

// The original fills every dot its edges touch, both ends and the last line too. The same area as an outline: the right
// side is one dot further right and the bottom one lower; a single top or bottom corner becomes two.
static int cut(PVtx *v, int n, int axis, float at, int keep_less) { // a convex outline against one edge, in place
    PVtx t[20];
    int m = 0;
    memcpy(t, v, n * sizeof *v);
#define CO(p) (axis ? (p)->y : (p)->x)
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float a = CO(&t[j]) - at, b = CO(&t[i]) - at;
        if (keep_less) a = -a, b = -b;
        if ((a < 0) != (b < 0)) {
            float k = a / (a - b);
            v[m] = t[i];
            v[m].x = t[j].x + (t[i].x - t[j].x) * k;
            v[m].y = t[j].y + (t[i].y - t[j].y) * k;
            if (axis)
                v[m].y = at;
            else
                v[m].x = at;
            m++;
        }
        if (b >= 0) v[m++] = t[i];
    }
    return m;
}
int poly_build(int fb, PVtx *v, u8 *len, float sx, float sy, int y0, float h, int inv, float t) {
    int m = 0, pair = t < 1 && before.n == list[fb].n;
    PVtx *end = v + POLY_VTX - 20;
    float w = 320 * sx;
    for (int q = 0; q < list[fb].n && v < end; q++) {
        const Poly *p = &list[fb].p[q];
        u32 c = pal32[p->col];
        if (!((c >> 15 ^ inv) & 1)) continue; // (a colour behind the sky)
        int n = 0;
        float x[4], y[4], area = 0, xy[8];
        for (int i = 0; i < 2 * p->n; i++) xy[i] = p->xy[i];
        if (pair && before.p[q].col == p->col && before.p[q].n == p->n) {
            const s16 *b = before.p[q].xy;
            int near = 1;
            for (int i = 0; i < 2 * p->n; i++)
                if (abs(b[i] - p->xy[i]) > 24) near = 0;
            if (near)
                for (int i = 0; i < 2 * p->n; i++) xy[i] = b[i] + (xy[i] - b[i]) * t;
        }
        for (int i = 0; i < p->n; i++)
            if (!n || xy[2 * i] != x[n - 1] || xy[2 * i + 1] != y[n - 1]) x[n] = xy[2 * i], y[n] = xy[2 * i + 1], n++;
        while (n > 1 && x[n - 1] == x[0] && y[n - 1] == y[0]) n--;
        for (int i = 0, j = n - 1; i < n; j = i++) area += x[j] * y[i] - x[i] * y[j];
        u32 a = p->half ? 128 : 255;
        if (p->fade) a = a * (16 - p->fade) >> 4;
        c = (c & 31) * 0x21 >> 2 | ((c >> 5 & 31) * 0x21 >> 2) << 8 | ((c >> 10 & 31) * 0x21 >> 2) << 16 | a << 24;
        PVtx *o = v;
        int far = 0;
#define PUT(X, Y)                                                                                                      \
    do {                                                                                                               \
        float X_ = (X) * sx, Y_ = ((Y) - y0) * sy;                                                                     \
        o->c = c;                                                                                                      \
        o->x = X_;                                                                                                     \
        o->y = Y_;                                                                                                     \
        o->z = 0;                                                                                                      \
        o++;                                                                                                           \
        far |= (X_ < 0) | (X_ > w) << 1 | (Y_ < 0) << 2 | (Y_ > h) << 3;                                               \
    } while (0)
        int st = area < 0 ? n - 1 : 1; // (walk it clockwise)
        for (int i = 0, k = 0; k < n; k++, i = (i + st) % n) {
            int pr = (i + n - st) % n, nx = (i + st) % n;
            float in = y[i] - y[pr], out = y[nx] - y[i], X = x[i], Y = y[i];
            if (in > 0) {
                if (out > 0)
                    PUT(X + 1, Y + 0.5f);
                else {
                    PUT(X + 1, Y + 1);
                    if (out < 0) PUT(X, Y + 1);
                }
            } else if (in < 0) {
                if (out < 0)
                    PUT(X, Y + 0.5f);
                else {
                    PUT(X, Y);
                    if (out > 0) PUT(X + 1, Y);
                }
            } else if (out > 0)
                PUT(X + 1, Y);
            else if (out < 0)
                PUT(X, Y + 1);
        }
        n = o - v;
        if (far & 1) n = cut(v, n, 0, 0, 0);
        if (far & 2 && n) n = cut(v, n, 0, w, 1);
        if (far & 4 && n) n = cut(v, n, 1, 0, 0);
        if (far & 8 && n) n = cut(v, n, 1, h, 1);
        if (n >= 3) {
            len[m++] = n;
            v += n;
        }
    }
    return m;
}
