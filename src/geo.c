// The races' 3D, worked out by the port itself ("native geometry").
//
// The game hands every model of a picture to its SH-2 routine 0x254c. Here that call only leaves the model's name and
// matrix (geo_take). When the frame is done (geo_done, geo_flip) the last two scenes are kept, and for each picture of
// the PSP geo_build works out all models at a moment between the two: this is what makes 60 pictures out of 20 steps.
//
// Order of the file: gathering, matching the matrices of two scenes, reading models (Kit), the vector loops with their
// C twins, one shape to an outline (shape), one model (model), the whole picture (geo_build).
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include "gen_own.h"
#include "sh2_rt.h"
#include "poly.h"
#include "geo.h"
#include "md.h"
#include "style.h"
#include "extra.h"
#define NI __attribute__((noinline))
PVtx geo_v[GEO_VTX] __attribute__((aligned(64)));
GFan geo_fan[GEO_FAN] __attribute__((aligned(64)));
static u8 *fresh; // the first line of geo_v not yet claimed for writing
int geo_nv, geo_nf;
u16 geo_key[GEO_FAN] __attribute__((aligned(64))), geo_order[GEO_FAN] __attribute__((aligned(64)));
int geo_far = 0x7000000, geo_most, geo_cells = 1000;

// ---- gathering: instead of working a model out, the translated code leaves its name and its matrix here
#define NMTX 96
#define NMOD 384
typedef struct {
    float m[12];
    u32 slot;
    s16 from;
    u8 spin, lit; // (a rival's lamps are)
    float at[3], speed, brake;
} Mtx; // rows x y z: three factors and the shift; `from`: its like in the step before
typedef struct {
    u32 ptr;
    u8 mtx, cpu, big, fade;
    float near;
} Mod;
typedef struct {
    int nm, n, mirror, used;
    float focal;
    Mtx m[NMTX];
    Mod o[NMOD];
} Scene;
static Scene sc[5];
static Scene *cap = &sc[0], *of[2], *cur, *prev;
static u32 came;
static int joined;
int geo_joined(void) { return joined; }
int geo_ready(void) { return cur != 0; }
int geo_step(void) { return (int)(frames - came); }
void geo_wiped(int fb) { of[fb] = 0; }
// The scene gathered so far belongs to frame buffer fb. The next is gathered into a record no picture needs any more.
void geo_done(int fb) {
    of[fb] = cap;
    for (int i = 0; i < 5; i++)
        if (&sc[i] != of[0] && &sc[i] != of[1] && &sc[i] != cur && &sc[i] != prev) {
            cap = &sc[i];
            break;
        }
    cap->n = cap->nm = 0;
}
#define WORLD 0x600ca00u // the track's matrix: the camera itself
// The course is a map of 32 by 32 squares, 2048 across. The game shows the ones up to four away the way the car points;
// the others the camera can see, further on or to the sides, up to geo_far, are added here.
static void further(Scene *c, int k, const Mod *like) {
    static u32 all[64 + 192];
    const float *m = c->m[k].m;
    int n = (s16)m16(sdram, 0xc10e), n0;
    if (n < 0 || n > 64) n = 0;
    for (int i = 0; i < n; i++) all[i] = m32a(sdram, 0xc000 + i * 4);
    n0 = n;
    u32 t = m32(rom, 0x7248 + (m16(ram68, 0xc8a0) & 0x1c)), empty = 0x2207fffe;
    if (geo_far > 0xff0000 && t >= 0x95c000 && t <= 0x961000) {
        t = t - 0x900000 + 0x100000;
        float cx = -(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]) / 2048,
              cz = -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / 2048; // where the camera is
        geo_most = 0;
        static struct {
            u32 p;
            float x, z;
        } square[32 * 32]; // the course's squares that hold something, and their middles
        static int nsq;
        static u32 of_t;
        if (t != of_t) {
            of_t = t;
            nsq = 0;
            for (int r = 0; r < 32; r++)
                for (int q = 0; q < 32; q++) {
                    u32 p = m32(rom, t + (r * 32 + q) * 4);
                    if (p == empty || p >> 24 != 0x22) continue;
                    square[nsq].p = p;
                    square[nsq].x = (q - 16 + .5f) * 2048;
                    square[nsq++].z = (15 - r + .5f) * 2048;
                }
        }
        const float ax = m[8] * 2048, az = m[10] * 2048, bx = m[0] * 2048, bz = m[2] * 2048, far = geo_far;
        for (int j = 0; j < nsq && n < 256; j++) {
            float dx = square[j].x - cx, dz = square[j].z - cz, z = ax * dx + az * dz;
            if (z < -0x300000 || z > far) continue;
            if (fabsf(bx * dx + bz * dz) > (z > 0 ? z : 0) * (170 / 112.f) + 0x300000) continue;
            u32 p = square[j].p;
            int i = 0;
            while (i < n0 && all[i] != p) i++;
            if (i == n0) {
                all[n++] = p;
                if (z > geo_most) geo_most = (int)z;
            }
        }
    }
    geo_fades(all, n);
    for (int i = n0; i < n && c->n < NMOD; i++) {
        Mod *o = &c->o[c->n++];
        *o = *like;
        o->ptr = all[i];
        o->cpu = 1;
        o->fade = geo_fade(all[i]);
    }
}
static u32 at_slot[2];
// The routine that sets a matrix: only its place in the game's table is remembered, it names the thing the matrix is
// for.
void sh_02514(SH2 *s) {
    at_slot[s->cpu] = s->r[13];
    gen_02514(s);
}
// A model on its way to the screen (r13: its address). Noted with its matrix; the first of the world's brings the
// rest of the course.
int geo_take(SH2 *s) { // true: taken
    Scene *c = cap;
    if (c->n >= NMOD) return 0;
    int fresh = 0;
    u32 slot = at_slot[s->cpu];
    int k = c->n ? c->o[c->n - 1].mtx : 0; // (mostly the same thing's as the last)
    if (k >= c->nm || c->m[k].slot != slot)
        for (k = 0; k < c->nm && c->m[k].slot != slot;) k++;
    if (k == c->nm) {
        if (k == NMTX) return 0;
        fresh = 1;
        c->nm++;
        Mtx *m = &c->m[k];
        m->slot = slot;
        m->from = -1;
        m->lit = 2;
        m->speed = m->brake = 0;
        for (int i = 0; i < 12; i++) m->m[i] = (float)(s32)m32a(s->da, 0x740 + i * 4) * (i % 4 == 3 ? 1 : 1 / 65536.f);
    }
    Mod *o = &c->o[c->n++];
    o->ptr = s->r[13];
    o->mtx = k;
    o->cpu = s->cpu;
    o->big = R32(0xc000071cu) == 0xc00001ceu;
    o->near = (float)(s32)m32a(s->da, 0x70c);
    c->focal = (float)(s32)m32a(s->da, 0x708);
    c->mirror = m16(s->da, 0x334) == 0x600b;
    if (fresh && slot == WORLD) {
        Mod like = *o;
        further(c, k, &like);
    }
    o->fade = slot == WORLD ? geo_fade(o->ptr) : 0;
    return 1;
}

// ---- which matrix of the step before is the same thing's
static int rival_lit(u32 slot);
#define CAR 0x600ca30u
static float jump(const Mtx *a, const Mtx *b) {
    float d = 0;
    for (int i = 3; i < 12; i += 4) d += fabsf(a->m[i] - b->m[i]);
    return d;
}
// How much it has turned: 3 for not at all.
static float turn(const Mtx *a, const Mtx *b) {
    float d = 0;
    for (int i = 0; i < 12; i++)
        if (i % 4 != 3) d += a->m[i] * b->m[i];
    return d;
} // 3 for the same way round
#define LEAP                                                                                                           \
    600000.f // nothing in the world gets this far in a step; what seems to has changed places in the game's tables
// Things that change places in the game's tables from step to step (cars, wheels, things by the road) are looked for
// among their kind.
static int family(u32 slot) {
    return slot >= 0x600cca0u && slot < 0x600d510u   ? 1 + (slot - 0x600cca0u) / 0x30 % 3
           : slot >= 0x600d510u && slot < 0x600d810u ? 4
                                                     : 0;
} // the cars' bodies, front and rear wheels; things by the road
// Finds for each matrix of the new scene the one it had in the scene before. No match, or another camera: no movement
// in between.
static void join(Scene *a, Scene *b) {
    joined = 0;
    if (!a || !b || !b->nm || a->mirror != b->mirror) return;
    int wa = -1, wb = -1;
    for (int i = 0; i < b->nm; i++)
        if (b->m[i].slot == WORLD) wb = i;
    for (int j = 0; j < a->nm; j++)
        if (a->m[j].slot == WORLD) wa = j;
    if (wa < 0 || wb < 0) return;
    const float *A = a->m[wa].m, *B = b->m[wb].m;
    if (turn(&a->m[wa], &b->m[wb]) < 2.5f) return; // (another camera)
    float v[3] = {-B[3], -B[7], 1048576.f - B[11]}, w[3], d = 0;
    for (int i = 0; i < 3; i++)
        w[i] = B[i] * v[0] + B[4 + i] * v[1] + B[8 + i] * v[2]; // what is ahead now: where was it?
    for (int i = 0; i < 3; i++)
        d += fabsf(A[4 * i] * w[0] + A[4 * i + 1] * w[1] + A[4 * i + 2] * w[2] + A[4 * i + 3] -
                   (i == 2 ? 1048576.f : 0));
    if (d > LEAP) return;
    for (int i = 0; i < b->nm; i++) {
        Mtx *q = &b->m[i];
        q->from = -1;
        q->spin = 0;
        if (i == wb) {
            q->from = wa;
            continue;
        }
        int k = -1, fam = family(q->slot);
        float best = LEAP;
        for (int j = 0; j < a->nm; j++)
            if (a->m[j].slot == q->slot) {
                float x = jump(&a->m[j], q);
                if (x < best) k = j, best = x;
            }
        if (k < 0 && fam)
            for (int j = 0; j < a->nm; j++)
                if (family(a->m[j].slot) == fam) {
                    float x = jump(&a->m[j], q);
                    if (x < best) k = j, best = x;
                }
        if (k >= 0) {
            q->from = k;
            q->spin = turn(&a->m[k], q) < 2.3f;
        } // (a wheel that has gone far round: only its place is followed)
        if (fam == 1 || q->slot == CAR) { // a car: how fast it goes, whether it brakes, and whether its lamps are lit
            const Mtx *o = k >= 0 ? &a->m[k] : 0;
            for (int j = 0; j < 3; j++)
                q->at[j] =
                    (B[j] * (q->m[3] - B[3]) + B[4 + j] * (q->m[7] - B[7]) + B[8 + j] * (q->m[11] - B[11])) / 64000;
            if (o && o->lit != 2) {
                float x = q->at[0] - o->at[0], y = q->at[1] - o->at[1], z = q->at[2] - o->at[2];
                q->speed = sqrtf(x * x + y * y + z * z); // metres a step, of a twentieth of a second
                float less = o->speed - q->speed, b = o->brake * .75f;
                if (less > .02f && o->speed > 0) b += less > .06f ? .5f : .25f;
                q->brake = b > 1 ? 1 : b < .04f ? 0 : b;
                q->lit = o->lit;
            } else
                q->lit = rival_lit(q->slot);
        }
    }
    joined = 1;
}
// A new picture of the game is on the screen.
void geo_flip(int fb) {
    Scene *n = of[fb];
    if (n == cur) return;
    prev = cur;
    cur = n;
    came = frames;
    join(prev, cur);
}

// The sky's place, between the step before and this one.
float sky_between(float t) {
    static u32 at = ~0u;
    static int from, to;
    int x = sky_x();
    if (at != came) {
        at = came;
        from = to;
        to = x;
    } else if (x != to)
        to = x;
    int d = ((to - from + 512) & 1023) - 512;
    return !joined || d > 200 || d < -200 ? to : from + d * t;
}

// ---- working out
// A model in the ROM is brought once into a form that is quick to work from: corners by fours for the vector unit,
// shapes 16 bytes each.
typedef struct {
    u16 i[4];
    u8 col, how;
    s16 n[3];
} Poly;                                                 // i: corner * 16; how: below; n: which way it faces
enum { TRI = 1, SHADED = 2, ONE_SIDED = 4, CLEAR = 8 }; // (and the kind of distance in bits 4-6)
typedef struct {
    float sx, sy, z;
    u32 c;
} Corner; // on the screen; c: which sides of the view it is outside of
enum { OUT_L = 1, OUT_R = 2, OUT_T = 4, OUT_B = 8, BEHIND = 16 };
typedef struct {
    u32 ptr;
    u16 nv, np;
    float x, y, z, r;
    s16 *v;
    Poly *p;
} Kit; // x y z r: the ball it fits in
#define KITS 4096
static Kit kits[KITS];
static int nkits;
static u8 *room, *room_at;
static int room_full;
static Kit loose;
#define ROOM 0x180000
static s16 loose_v[1032 * 4] __attribute__((aligned(16)));
static Poly loose_p[1400] __attribute__((aligned(16)));
static Corner tv[1032] __attribute__((aligned(16)));
static int kit_read(Kit *k, const u8 *base, u32 a, u32 lim, s16 *v, Poly *p,
                    int maxp) { // the game's model into v and p; the shapes' number
    const s16 *r = (const s16 *)(base + a), *end = (const s16 *)(base + lim);
    int n = *r;
    r += 2;
    int lo[3] = {32767, 32767, 32767}, hi[3] = {-32768, -32768, -32768};
    for (int i = 0; i < n; i++, r += 3) {
        v[i * 4] = r[0];
        v[i * 4 + 1] = r[1];
        v[i * 4 + 2] = r[2];
        v[i * 4 + 3] = 1;
        for (int j = 0; j < 3; j++) {
            if (r[j] < lo[j]) lo[j] = r[j];
            if (r[j] > hi[j]) hi[j] = r[j];
        }
    }
    for (int i = n; i & 3; i++) memcpy(v + i * 4, v + (n - 1) * 4, 8);
    float dx = (hi[0] - lo[0]) * .5f, dy = (hi[1] - lo[1]) * .5f, dz = (hi[2] - lo[2]) * .5f;
    k->x = (hi[0] + lo[0]) * .5f;
    k->y = (hi[1] + lo[1]) * .5f;
    k->z = (hi[2] + lo[2]) * .5f;
    k->r = sqrtf(dx * dx + dy * dy + dz * dz) + 1;
    k->nv = n;
    int s0 = -1, s1 = -1, s2 = -1, s3 = -1, np = 0;
#define V()                                                                                                            \
    ({                                                                                                                 \
        u32 i_ = (u32) * r++ >> 4;                                                                                     \
        i_ < (u32)n ? (int)i_ : -1;                                                                                    \
    })
    while (r < end && np < maxp) {
        int w = *r++, kind = w >> 8 & 14;
        if (kind == 12) break;
        u32 col;
        if (kind == 0) {
            col = *r++;
            s0 = V();
            s1 = V();
        } else if (kind == 2) {
            s1 = s3;
            col = *r++;
        } else if (kind == 4) {
            s0 = s3;
            s1 = s2;
            col = *r++;
        } else {
            s0 = s2;
            col = *r++;
        }
        s2 = V();
        s3 = col & 1 ? s2 : V();
        const s16 *N = r;
        if (w & 32) r += 3;
        int l = w & 1 ? s2 : s3;
        if ((s0 | s1 | s2 | l) < 0) continue;
        Poly *q = &p[np++];
        q->i[0] = s0 * 16;
        q->i[1] = s1 * 16;
        q->i[2] = s2 * 16;
        q->i[3] = l * 16;
        q->col = col >> 8;
        q->how = (w & 1 ? TRI : 0) | (w & 32 ? SHADED : 0) | (w & 16 ? ONE_SIDED : 0) | (col & 2 ? CLEAR : 0) |
                 (w & 14) << 3;
        if (w & 32)
            q->n[0] = N[0], q->n[1] = N[1], q->n[2] = N[2];
        else
            q->n[0] = q->n[1] = q->n[2] = 0;
    }
    return k->np = np;
}
// The model at this address, ready to work with. Those in the ROM are read once and kept, those in RAM every time.
static const Kit *kit(u32 ptr) {
    int rom_ = (ptr >> 24 & 0xdf) == 2;
    const u8 *base = rom_ ? rom : sdram;
    u32 a = ptr & (rom_ ? 0x3ffffe : 0x3fffe), lim = rom_ ? ROM_SIZE - 64 : 0x40000 - 64;
    Kit *k = &loose;
    if (rom_) {
        u32 h = (ptr >> 1 ^ ptr >> 11) & (KITS - 1);
        while (kits[h].ptr && kits[h].ptr != ptr) h = (h + 1) & (KITS - 1);
        k = &kits[h];
        if (k->ptr) return k;
    }
    int n = a < lim ? *(const s16 *)(base + a) : 0;
    if (n <= 0 || n > 1024 || a + 4 + n * 6u > lim) return 0;
    kit_read(&loose, base, a, lim, loose_v, loose_p, 1400);
    loose.v = loose_v;
    loose.p = loose_p;
    if (!rom_) return &loose; // (those in RAM may change: read every time. They are few.)
    if (!room) {
        room = malloc(ROOM + 15);
        room_at = room ? (u8 *)(((uintptr_t)room + 15) & ~(uintptr_t)15) : 0;
    }
    u32 vn = ((n + 3) & ~3) * 8, pn = loose.np * sizeof(Poly);
    if (!room || nkits > KITS * 3 / 4 || room_at + vn + pn > room + ROOM) {
        room_full = 1;
        return &loose;
    } // (start again with the next picture)
    *k = loose;
    k->ptr = ptr;
    k->v = (s16 *)room_at;
    k->p = (Poly *)(room_at + vn);
    memcpy(k->v, loose_v, vn);
    memcpy(k->p, loose_p, pn);
    room_at += vn + pn;
    nkits++;
    return k;
}

// The two inner loops: vec.S for the PSP's vector unit; the same in C, should that not do what is expected of it.
typedef void Loop(const void *, void *, int, const float *);
// vec_corners of vec.S in C: model corners to screen dots, with the sides of the view each lies outside of.
static void c_corners(const void *in, void *out, int fours, const float *k) {
    const s16 *q = in;
    Corner *o = out;
    for (int i = 0; i < fours * 4; i++, q += 4, o++) {
        float X = q[0], Y = q[1], Z = q[2];
        const float *a = k;
#define ROW(n) (X * a[(n) * 4] + Y * a[(n) * 4 + 1] + Z * a[(n) * 4 + 2] + a[(n) * 4 + 3])
        float z = ROW(2), f = 1 / z;
        o->z = z;
        o->sx = ROW(0) * f;
        o->sy = ROW(1) * f;
        o->c = (ROW(4) < 0) | (ROW(5) < 0) << 1 | (ROW(6) < 0) << 2 | (ROW(7) < 0) << 3 | (ROW(3) >= 0) << 4;
    }
}
// vec_shapes of vec.S in C: the box around each shape, which way round it is, its distances and its shade.
static void c_shapes(const void *in, void *out, int n, const float *k) {
    const void *const *l = in;
    float *o = out;
    for (; n; n--, l += 5, o += 12) {
        const Corner *a = l[0], *b = l[1], *c = l[2], *d = l[3];
        const Poly *p = l[4];
        int sh = (int)floorf(p->n[0] * k[1] + p->n[1] * k[2] + p->n[2] * k[3]);
#define LEAST(f) fminf(fminf(a->f, b->f), fminf(c->f, d->f))
#define MOST(f) fmaxf(fmaxf(a->f, b->f), fmaxf(c->f, d->f))
        o[0] = LEAST(sx);
        o[1] = LEAST(sy);
        o[2] = LEAST(z);
        memcpy(&o[3], &sh, 4);
        o[4] = MOST(sx);
        o[5] = MOST(sy);
        o[6] = MOST(z);
        int fl = (o[0] < -k[8]) | (o[1] < -k[9]) << 1 | (o[4] > k[10]) << 2 | (o[5] > k[11]) << 3;
        if (o[4] <= -k[4] || o[5] <= -k[5] || o[0] >= k[6] || o[1] >= k[7] || o[5] - o[1] < k[16]) fl |= 32;
        o[8] = (b->sx - a->sx) * (c->sy - b->sy) - (b->sy - a->sy) * (c->sx - b->sx);
        o[9] = (c->sx - a->sx) * (d->sy - b->sy) - (c->sy - a->sy) * (d->sx - b->sx);
        o[10] = a->z + b->z + c->z;
        o[11] = o[10] + d->z;
        if (o[8] * k[17] > k[18]) fl |= 16;
        memcpy(&o[7], &fl, 4);
    }
}
// vec_edges of vec.S in C: the outline of n corners half a dot further out, two points for each, as a fan. How many of
// the edges are not level.
static int c_edges(const void *in, void *out, u32 c, const float *k, int n) {
    const Corner *const *p = in;
    PVtx *o = out;
    int s = p[0]->sy - p[n - 1]->sy > 0 ? 1 : -1, ok = 0;
    for (int i = 0; i < n; i++, o += 2) {
        float d = p[i + 1 == n ? 0 : i + 1]->sy - p[i]->sy;
        int t = (d > 0) - (d < 0);
        o[0].c = o[1].c = c;
        o[0].x = p[i]->sx + s * k[0];
        o[1].x = p[i]->sx + t * k[0];
        o[0].y = o[1].y = p[i]->sy + (s - t) * k[1];
        o[0].z = o[1].z = 0;
        ok += t != 0;
        s = t;
    }
    return ok == n ? n == 4 ? 0x40800000 : 0x40400000 : 0; // (4 and 3 as floats)
}
typedef int Edges(const void *, void *, u32, const float *);
static int c_edges4(const void *p, void *o, u32 c, const float *k) { return c_edges(p, o, c, k, 4); }
static int c_edges3(const void *p, void *o, u32 c, const float *k) { return c_edges(p, o, c, k, 3); }
#ifdef PSP
Loop vec_corners, vec_shapes;
int vec_edges4(const void *, void *, u32, const float *), vec_edges3(const void *, void *, u32, const float *);
Loop vec_light;
int vec_reach(const void *, void *, int, const float *);
#else
int vec_corners_c(const void *, void *, int, const float *), vec_shapes_c(const void *, void *, int, const float *);
int vec_edges4_c(const void *, void *, u32, const float *), vec_edges3_c(const void *, void *, u32, const float *);
int vec_light_c(const void *, void *, int, const float *), vec_reach_c(const void *, void *, int, const float *);
#define vec_light vec_light_c
#define vec_reach vec_reach_c
#define vec_corners vec_corners_c
#define vec_shapes vec_shapes_c
#define vec_edges4 vec_edges4_c
#define vec_edges3 vec_edges3_c
#endif
static Loop *corners = c_corners, *shapes3 = c_shapes;
static Edges *edges4 = c_edges4, *edges3 = c_edges3;
int geo_vec = 1; // geo_vec: 1 try it, 2 in use, 0 not
static const GView *G;
static float focal, nearz;
static struct {
    float fx, fy, ox, oy, gx, gy, w, h;
} S; // from the camera to the screen, and the screen's sides
static int trim(PVtx *v, int n, int axis, float at,
                int less) { // a convex outline against one edge of the screen, in place
    PVtx t[24];
    int m = 0;
    memcpy(t, v, n * sizeof *v);
#define CO(p) (axis ? (p)->y : (p)->x)
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float a = CO(&t[j]) - at, b = CO(&t[i]) - at;
        if (less) a = -a, b = -b;
        if ((a < 0) != (b < 0)) {
            float k = a / (a - b);
            v[m].x = t[j].x + (t[i].x - t[j].x) * k;
            v[m].y = t[j].y + (t[i].y - t[j].y) * k;
            v[m].z = t[j].z + (t[i].z - t[j].z) * k;
            v[m].c = t[i].c;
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
// A distance as a number below GEO_BUCKET. As fine as the original's within the four squares it draws, coarser beyond.
INL int bucket(s32 depth) {
    int b = depth < 0x100000    ? depth >> 11
            : depth < 0x1000000 ? 384 + (depth >> 13)
                                : 2432 + ((depth - 0x1000000) >> 16);
    return b < 0 ? 0 : b >= GEO_BUCKET ? GEO_BUCKET - 1 : b;
}
// A float's bits as an integer: above, at or below zero like the float itself.
INL s32 sign_of(float f) {
    s32 u;
    memcpy(&u, &f, 4);
    return u;
} // (above, at or below zero, as a number)
// The outline of n corners half a dot further out all round, as a fan at v; its length. (The original fills every dot
// its edges touch.) Corner by corner: any number of them, and edges that are level.
NI static int outline(PVtx *v, const Corner *const *p, int n, u32 c, float turn) {
    PVtx *o = v;
    const float gx = S.gx, gy = S.gy;
#define PUT(X, Y) (o->c = c, o->x = (X), o->y = (Y), o->z = 0, o++)
    float x[8], y[8];
    s32 d[8];
    int m = 0;
    for (int i = 0; i < n; i++) { // clockwise
        const Corner *q = p[turn >= 0 ? i : n - 1 - i];
        float X = q->sx, Y = q->sy;
        if (m && X == x[m - 1] && Y == y[m - 1]) continue;
        x[m] = X;
        y[m] = Y;
        m++;
    }
    while (m > 1 && x[m - 1] == x[0] && y[m - 1] == y[0]) m--;
    if (m < 2) return 0;
    for (int i = 0; i + 1 < m; i++) d[i] = sign_of(y[i + 1] - y[i]);
    d[m - 1] = sign_of(y[0] - y[m - 1]);
    s32 in = d[m - 1];
    for (int i = 0; i < m; i++) {
        s32 out = d[i];
        float X = x[i], Y = y[i];
        if (in > 0 && out > 0)
            PUT(X + gx, Y);
        else if (in < 0 && out < 0)
            PUT(X - gx, Y);
        else if (in > 0 && out < 0)
            PUT(X + gx, Y + gy), PUT(X - gx, Y + gy);
        else if (in < 0 && out > 0)
            PUT(X - gx, Y - gy), PUT(X + gx, Y - gy);
        else if (in > 0)
            PUT(X + gx, Y + gy);
        else if (in < 0)
            PUT(X - gx, Y - gy);
        else if (out > 0)
            PUT(X + gx, Y - gy);
        else if (out < 0)
            PUT(X - gx, Y + gy);
        in = out;
    }
    return o - v;
}
static const u32 *paint;                            // the colours, ready for the chip; 0: not drawn
static float KE[2][4] __attribute__((aligned(16))); // for vec_edges: half a dot, for shapes one way round and the other
// Room for n more corners at v: claimed for writing, so nothing is read from memory for it.
INL void claim(PVtx *v, int n) {
    u8 *f = fresh, *end = (u8 *)(v + n);
    for (; f < end; f += 64) LINE_NEW(f);
    fresh = f;
}
// An outline cut at the edges of the screen it reaches over. Its length.
NI static int cut_off(PVtx *v, int m, int over) {
    if (over & 1 && m) m = trim(v, m, 0, 0, 0);
    if (over & 4 && m) m = trim(v, m, 0, S.w, 1);
    if (over & 2 && m) m = trim(v, m, 1, 0, 0);
    if (over & 8 && m) m = trim(v, m, 1, S.h, 1);
    return m;
}
// The fan of m corners at v is number i: its place in the picture, and the chip's words for it.
INL void note(int i, const PVtx *v, int m, s32 depth, u32 c) {
    geo_key[i] = GEO_BUCKET - 1 - bucket(depth) | (c < 0xff000000) << 15;
    geo_fan[i].v = FAN_AT(v);
    geo_fan[i].n = 4 << 24 | 5 << 16 | m;
}
// ---- the cars' lamps. (A metre is 1000 of the models' units; the ground is at height 0 of a car's space.)
#define LAMPS 3
PVtx geo_lv[GEO_LIT];
GLit geo_lit[GEO_LITS];
int geo_nl, geo_lamps, geo_smooth;
static int lit_n;
int lamps_can(void) { return opt_time == NIGHT && m8(ram68, 0xc8c9) == 2; }
typedef struct {
    float m[12];                                             // the camera's place of a point of the car, in metres
    float brake, dist;                                       // 0..1; metres from the camera
    float far;                                               // the depth, in metres, beyond which it lights nothing
    float light[16] __attribute__((aligned(16))), reach[28]; // for vec_light and vec_reach
    u32 slot;
    int own, on; // the player's; its lamps are lit
} Lamp;
static Lamp lamp[LAMPS];
static int nlamp, cells; // the cars whose lamps count in this picture, nearest first; what may still be cut up in it
static float lamp_z;     // nothing further than this gets any light
static u32 owner;        // whose part the model being worked out is: a car's body by its slot, or 0
static u32 chance;       // this race's
#define NOSE 2.f
#define TAIL -1.95f // (of the car, in metres, and how far its beams go)
#define REACH 105.f
static const float hour_[3] = {.27f, .33f, .56f}; // the hour's own light
// vec_light's numbers: two dipped beams, wider with the way, soft at their sides, cut off above; what spills to the
// sides near the car; the tail lamps' red on the road. Then the camera, the shape's colour in the hour's light, the
// beams' and the red one, how many lamps and each of them.
enum { KL_COLOUR = 32, KL_LAMPS = 48 };
static float KL[KL_LAMPS + 16 * LAMPS] __attribute__((aligned(16))) = {
    .95f, .29f, .8f, 1.45f, 1 / 46.f, -.45f, .8f,         .055f, REACH / 50, -1 / 50.f, .3f,  .14f, 2.6f, .42f,
    .42f, .4f,  .5f, .25f,  1 / 26.f, 2.9f,  TAIL - NOSE, 1.3f,  .35f,       1 / 8.f,   .45f, -.3f, -.2f, .17f};
INL float in01(float a) { return a < 0 ? 0 : a > 1 ? 1 : a; }
// vec_light of vec.S in C.
static void c_light(const void *in, void *out, int fours, const float *k) {
    float P[24];
    memcpy(P, in, sizeof P);
    PVtx *o = out;
    int on;
    memcpy(&on, k + KL_LAMPS - 4, 4);
    for (; fours; fours--)
        for (int i = 0; i < 4; i++, o++) {
            float X = P[i], Y = P[4 + i], Z = P[8 + i], B = 0, R = 0;
            for (const float *L = k + KL_LAMPS, *e = L + 16 * on; L < e; L += 16) {
                float x = L[0] * X + L[1] * Y + L[2] * Z + L[3], y = L[4] * X + L[5] * Y + L[6] * Z + L[7],
                      d = L[8] * X + L[9] * Y + L[10] * Z + L[11];
                if (d >= k[25]) {
                    float w = 1 / (k[0] + k[1] * d), p = (x + k[2]) * w, q = (x - k[2]) * w,
                          up = y + k[5] > 0 ? y + k[5] : 0;
                    p = in01(1 - p * p);
                    q = in01(1 - q * q);
                    up /= k[6] + k[7] * d;
                    float way = d * k[4], beam = (p * p + q * q) * in01(k[10] + k[11] * d) * in01(k[8] + k[9] * d) *
                                                 k[3] / ((1 + way * way) * (1 + up * up));
                    p = x / (k[12] + k[13] * d);
                    p = in01(1 - p * p);
                    up = y - k[15] > 0 ? y - k[15] : 0;
                    beam += p * p * in01(1 - k[18] * d) * in01(k[16] + k[17] * d) * k[14] / (1 + up);
                    B += beam * L[12];
                }
                d = k[20] - d;
                if (d >= k[26]) {
                    float p = x / (k[21] + k[22] * d), f = in01(1 - k[23] * d), h = k[24] - (y > 0 ? y : 0);
                    if (h > 0) R += in01(1 - p * p) * f * f * h * L[13];
                }
            }
            float s = 1 - k[27] * (B + R < k[19] ? B + R : k[19]); // (strong light gains less)
            o->c = 0;
            for (int j = 0; j < 4; j++) {
                float v = k[32 + j] + (k[36 + j] * B + k[40 + j] * R) * s;
                o->c |= (u32)(v > 255 ? 255 : v) << 8 * j;
            }
            o->x = X * k[28] / Z + k[30];
            o->y = Y * k[29] / Z + k[31];
            o->z = 0;
            for (int j = 0; j < 12; j += 4) P[j + i] += P[12 + j + i];
        }
}
// vec_reach of vec.S in C.
static int c_reach(const void *in, void *o, int n, const float *k) {
    const float *P = in;
    int c[8] = {0};
    (void)o, (void)n;
    for (int i = 0; i < 4; i++) {
        float x = k[0] * P[i] + k[1] * P[4 + i] + k[2] * P[8 + i] + k[3],
              d = k[8] * P[i] + k[9] * P[4 + i] + k[10] * P[8 + i] + k[11], wide = k[14] + k[15] * d, e = k[16] - d;
        c[0] += d<k[12], c[1] += d> k[13], c[2] += x > wide, c[3] += x < -wide;
        c[4] += e<k[18], c[5] += e> k[19], c[6] += x > k[17], c[7] += x < -k[17];
    }
    int a = 0, b = 0;
    for (int i = 0; i < 4; i++) a += c[i] == 4, b += c[4 + i] == 4;
    return a + b * 256;
}
static Loop *light = c_light;
typedef int Reach(const void *, void *, int, const float *);
static Reach *reach = c_reach;
// Which rivals drive with their lamps lit: about two in three.
static int rival_lit(u32 slot) {
    u32 h = (chance ^ slot * 0x9e3779b9u) * 2654435761u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return h % 100u < 64u;
}
static u32 owner_of(u32 slot) {
    if (slot >= CAR && slot < 0x600cca0u) return CAR;
    return slot >= 0x600cca0u && slot < 0x600d510u ? slot - (slot - 0x600cca0u) % 0x90 : 0;
}
static void lamps_find(const Scene *b, float (*mm)[12]) {
    static int was;
    nlamp = 0;
    int can = lamps_can();
    if (can && !was) chance = frames;
    was = can;
    if (!can) return;
    float far = 0;
    cells = geo_cells;
    for (int k = 0; k < b->nm; k++) {
        const Mtx *q = &b->m[k];
        int own = q->slot == CAR;
        if (!own && family(q->slot) != 1) continue;
        Lamp L;
        for (int i = 0; i < 12; i++) L.m[i] = mm[k][i] * (i % 4 == 3 ? 1 / 64000.f : 1);
        L.own = own;
        L.slot = q->slot;
        L.on = own ? geo_lamps : q->lit;
        L.brake = own && !game_replay() ? pad[0] >> 6 & 1 : q->brake;
        L.dist = sqrtf(L.m[3] * L.m[3] + L.m[7] * L.m[7] + L.m[11] * L.m[11]);
        if (L.dist > 160 || L.m[11] < -90) continue;
        float s = 1 / (L.m[0] * L.m[0] + L.m[4] * L.m[4] + L.m[8] * L.m[8] + 1e-9f), *r = L.light;
        for (int i = 0; i < 3; i++, r += 4) { // the car's space (z from its nose on) from the camera's
            for (int j = 0; j < 3; j++) r[j] = L.m[4 * j + i] * s;
            r[3] = -(r[0] * L.m[3] + r[1] * L.m[7] + r[2] * L.m[11]) - (i == 2 ? NOSE : 0);
        }
        L.light[12] = L.on ? 1 : 0;
        L.light[13] = (L.on ? .55f : 0) + 1.1f * L.brake;
        L.light[14] = L.light[15] = 0;
        static const float side[16] = {-.3f, REACH, 2.6f, .42f, TAIL - NOSE, 3.6f, -.2f, 8, 256};
        memcpy(L.reach, L.light, 48);
        memcpy(L.reach + 12, side, sizeof side);
        L.far = L.m[11] + 9 + (L.on ? (L.m[10] > 0 ? L.m[10] : 0) * REACH + 30 : 0);
        if (own) L.dist = -1; // (always the first)
        int at = nlamp < LAMPS ? nlamp++ : LAMPS - 1;
        if (at == LAMPS - 1 && nlamp == LAMPS && lamp[at].slot && lamp[at].dist < L.dist && at < nlamp - 1) continue;
        while (at > 0 && lamp[at - 1].dist > L.dist) lamp[at] = lamp[at - 1], at--;
        lamp[at] = L;
    }
    for (int i = 0; i < nlamp; i++)
        if (lamp[i].far > far) far = lamp[i].far;
    lamp_z = far * 64000;
    const float g[4] = {S.fx, -S.fy, S.ox, S.oy};
    memcpy(KL + 28, g, sizeof g);
}
// trim, for corners with colours of their own.
static u32 between(u32 a, u32 b, float k) {
    u32 c = 0;
    for (int i = 0; i < 24; i += 8) {
        int x = a >> i & 255, y = b >> i & 255;
        c |= (u32)(x + (int)((y - x) * k)) << i;
    }
    return c | (a & 0xff000000);
}
static int trim_lit(PVtx *v, int n) {
    PVtx t[24];
    for (int s = 0; s < 4 && n; s++) {
        int m = 0;
        memcpy(t, v, n * sizeof *v);
        for (int i = 0, j = n - 1; i < n; j = i++) {
            float a = s == 0   ? t[j].x
                      : s == 1 ? S.w - t[j].x
                      : s == 2 ? t[j].y
                               : S.h - t[j].y,
                  b = s == 0   ? t[i].x
                      : s == 1 ? S.w - t[i].x
                      : s == 2 ? t[i].y
                               : S.h - t[i].y;
            if ((a < 0) != (b < 0)) {
                float k = a / (a - b);
                v[m].x = s == 0 ? 0 : s == 1 ? S.w : t[j].x + (t[i].x - t[j].x) * k;
                v[m].y = s == 2 ? 0 : s == 3 ? S.h : t[j].y + (t[i].y - t[j].y) * k;
                v[m].z = 0;
                v[m++].c = between(t[j].c, t[i].c, k);
            }
            if (b >= 0) v[m++] = t[i];
        }
        n = m;
    }
    return n;
}
// A shape of three or four corners and its colour's number, in reach of a lamp: in the light its corners get, a large
// one cut into a finer grid. False: no lamp reaches it.
#define GRID 8
NI static int lit_shape(const Corner *const *l, int n, int col, u32 a, s32 depth, float turn) {
    static float in[24] __attribute__((aligned(16)));
    float *X = in, *Y = in + 4, *Z = in + 8, least = 1e9f;
    const float ux = 1 / S.fx, uy = 1 / S.fy;
    for (int k = 0; k < 4; k++) {
        const Corner *q = l[k < n ? k : n - 1];
        float z = q->z * (1 / 64000.f);
        X[k] = (q->sx - S.ox) * z * ux;
        Y[k] = (S.oy - q->sy) * z * uy;
        Z[k] = z;
        if (z < least) least = z;
    }
    int on = 0;
    float *to = KL + KL_LAMPS;
    for (int i = 0; i < nlamp; i++) {
        const Lamp *L = &lamp[i];
        if (L->slot == owner || least > L->far) continue; // (not its own car)
        int r = reach(in, 0, 0, L->reach);
        if ((r & 255 || !L->on) && (r > 255 || L->light[13] <= 0)) continue;
        memcpy(to, L->light, sizeof L->light);
        to += 16;
        on++;
    }
    if (!on || geo_nf > GEO_FAN - 80 || geo_nv > GEO_VTX - 600) return 0;
    geo_smooth = 1;
    memcpy(&KL[KL_LAMPS - 4], &on, 4);
    {
        u32 day = pal32[col];
        const float d[3] = {(day & 31) * 8.23f, (day >> 5 & 31) * 8.23f, (day >> 10 & 31) * 8.23f};
        float *k = KL + KL_COLOUR;
        for (int i = 0; i < 3; i++) {
            static const float beam[3] = {1, .93f, .75f}, red[3] = {1, .07f, .05f};
            k[i] = d[i] * hour_[i];
            k[4 + i] = d[i] * beam[i];
            k[8 + i] = d[i] * red[i];
        }
        k[3] = a >> 24;
    }
    int way[4], over = 0; // way: of each edge, up or down the screen
    const float gx = turn < 0 ? -S.gx : S.gx, gy = .5f * S.gy;
    for (int k = 0; k < n; k++) {
        const Corner *q = l[k];
        float d = l[(k + 1) % n]->sy - q->sy;
        way[k] = (d > 0) - (d < 0);
        over |= q->sx < S.gx || q->sx > S.w - S.gx || q->sy < S.gy || q->sy > S.h - S.gy;
    }
    for (int k = 0, s = 0; k < 2 * n; k++) { // (a level one goes as the one before it)
        if (way[k % n])
            s = way[k % n];
        else
            way[k % n] = s;
    }
    float u = 0, w = 0;
    for (int i = 0; i < 12; i += 4) {
        float d = in[i + 1] - in[i], e = in[i + 2] - in[i + 3], f = in[i + 3] - in[i], g = in[i + 2] - in[i + 1];
        u += d * d > e * e ? d * d : e * e;
        w += f * f > g * g ? f * f : g * g;
    }
    float cell = least > 5 ? 1 / (.8f + .13f * (least - 5)) : 1.25f;
    int nu = (int)(sqrtf(u) * cell) + 1, nw = (int)(sqrtf(w) * cell) + 1;
    if (nu > GRID) nu = GRID;
    if (nw > GRID) nw = GRID;
    static PVtx g[GRID + 1][GRID + 4] __attribute__((aligned(16)));
    if (nu * nw == 1 || cells < nu * nw) { // small: the outline, in the light its corners get
        light(in, g[0], 1, KL);
        PVtx *v = geo_v + geo_nv, *o = v;
        claim(v, 24);
        for (int k = 0; k < n; k++, o += 2) {
            int s = way[(k + n - 1) % n], t = way[k];
            o[0].c = o[1].c = g[0][k].c;
            o[0].x = l[k]->sx + s * gx;
            o[1].x = l[k]->sx + t * gx;
            o[0].y = o[1].y = l[k]->sy + (s - t) * gy;
            o[0].z = o[1].z = 0;
        }
        int m = 2 * n;
        if (over) m = trim_lit(v, m);
        if (m < 3) return 1;
        note(geo_nf++, v, m, depth, a);
        geo_nv += m;
        return 1;
    }
    cells -= nu * nw;
    const float iu = 1.f / nu, iw = 1.f / nw;
    for (int j = 0; j <= nw; j++) {
        static float row[24] __attribute__((aligned(16)));
        float t = j * iw;
        for (int i = 0; i < 12; i += 4) {
            float e = in[i] + (in[i + 3] - in[i]) * t, f = in[i + 1] + (in[i + 2] - in[i + 1]) * t, d = (f - e) * iu;
            row[i] = e;
            row[i + 1] = e + d;
            row[i + 2] = e + 2 * d;
            row[i + 3] = e + 3 * d;
            row[12 + i] = row[13 + i] = row[14 + i] = row[15 + i] = 4 * d;
        }
        light(row, g[j], (nu + 4) >> 2, KL);
    }
    { // its edges go out by half a dot, as an outline's
        const int ab = way[0], bc = way[1], cd = way[n == 4 ? 2 : 1], da = way[n - 1];
        for (int i = 1; i < nu; i++) g[0][i].x += ab * gx, g[nw][i].x += cd * gx;
        for (int j = 1; j < nw; j++) g[j][0].x += da * gx, g[j][nu].x += bc * gx;
        PVtx *q = &g[0][0];
        q->x += (da + ab) * .5f * gx, q->y += (da - ab) * gy;
        q = &g[0][nu];
        q->x += (ab + bc) * .5f * gx, q->y += (ab - bc) * gy;
        q = &g[nw][nu];
        q->x += (bc + cd) * .5f * gx, q->y += (bc - cd) * gy;
        q = &g[nw][0];
        q->x += (cd + da) * .5f * gx, q->y += (cd - da) * gy;
    }
    for (int j = 0; j < nw; j++) {
        if (!over) {
            PVtx *v = geo_v + geo_nv, *o = v;
            claim(v, 2 * GRID + 2);
            for (int i = 0; i <= nu; i++) *o++ = g[j][i], *o++ = g[j + 1][i];
            note(geo_nf, v, o - v, depth, a);
            geo_fan[geo_nf++].n -= 1 << 16; // (a strip)
            geo_nv += o - v;
        } else
            for (int i = 0; i < nu; i++) {
                const PVtx q[4] = {g[j][i], g[j][i + 1], g[j + 1][i + 1], g[j + 1][i]};
                int out = 0, all = 15;
                for (int k = 0; k < 4; k++) {
                    int c = (q[k].x < 0) | (q[k].x > S.w) << 1 | (q[k].y < 0) << 2 | (q[k].y > S.h) << 3;
                    out |= c, all &= c;
                }
                if (all) continue;
                PVtx *v = geo_v + geo_nv;
                claim(v, 24);
                v[0] = q[0], v[1] = q[1], v[2] = q[2], v[3] = q[3];
                int m = out ? trim_lit(v, 4) : 4;
                if (m < 3) continue;
                note(geo_nf++, v, m, depth, a);
                geo_nv += m;
            }
    }
    return 1;
}
// Equal but for rounding.
static int close_to(float a, float b) {
    float d = fabsf(a - b), m = fabsf(a) + fabsf(b);
    return d <= m * 2e-5f + 1e-3f;
}
static void vec_try(void) { // does the vector unit say what C says?
    static s16 v[16 * 4] __attribute__((aligned(16)));
    static Corner A[16] __attribute__((aligned(16))), B[16] __attribute__((aligned(16)));
    static float k[44] __attribute__((aligned(16))), n[24] __attribute__((aligned(16))),
        ra[12 * 12] __attribute__((aligned(16))), rb[12 * 12] __attribute__((aligned(16)));
    static Poly p[12] __attribute__((aligned(16)));
    const void *la[12 * 5], *lb[12 * 5];
    u32 s = 12345;
    int ok = 1;
#define RND(m) ((float)(int)((s = s * 1103515245 + 12345) >> 16 & 0x7fff) / 16384.f * (m) - (m))
    for (int i = 0; i < 16; i++) {
        v[i * 4] = (s16)RND(3000);
        v[i * 4 + 1] = (s16)RND(3000);
        v[i * 4 + 2] = (s16)RND(3000);
        v[i * 4 + 3] = 1;
    }
    for (int i = 0; i < 32; i++) k[i] = RND(90);
    for (int i = 3; i < 32; i += 4) k[i] = RND(30000);
    k[11] = 2000000;
    for (int i = 0; i < 8; i++) k[i] *= 300;
    for (int i = 0; i < 4; i++) k[12 + i] = -k[8 + i], k[32 + i] = 0, k[36 + i] = 1 << i, k[40 + i] = 0;
    k[15] += 2050000;
    k[40] = 16; // (nothing near where rounding would decide)
    c_corners(v, A, 4, k);
    vec_corners(v, B, 4, k);
    int seen = 0, flags = 0, all = 63, bright = 0, sides = 0;
    for (int i = 0; i < 16; i++) {
        seen |= A[i].c;
        if (A[i].c != B[i].c || !close_to(A[i].sx, B[i].sx) || !close_to(A[i].sy, B[i].sy) || !close_to(A[i].z, B[i].z))
            ok = 0;
    }
    n[0] = 0;
    n[1] = .011f;
    n[2] = -.007f;
    n[3] = .003f;
    {
        static const float m[20] = {5, 5, 5, 5, 9, 9, 9, 9, 1, 2, 4, 8, 25, -1, -20, 0, 1, 32, 32, 16};
        memcpy(n + 4, m, sizeof m);
    }
    for (int i = 0; i < 12; i++) {
        for (int j = 0; j < 4; j++) la[i * 5 + j] = &A[(i * 5 + j * 3) & 15], lb[i * 5 + j] = &B[(i * 5 + j * 3) & 15];
        for (int j = 0; j < 3; j++) p[i].n[j] = (s16)RND(16000);
        p[i].col = i;
        p[i].how = 255;
        la[i * 5 + 4] = lb[i * 5 + 4] = &p[i];
    }
    c_shapes(la, ra, 12, n);
    vec_shapes(la, rb, 12, n);
    for (int i = 0; i < 12 * 12; i++)
        if (i % 12 == 3) {
            if (memcmp(ra + i, rb + i, 4)) ok = 0;
        } else if (i % 12 == 7) {
            int a, b;
            memcpy(&a, ra + i, 4);
            memcpy(&b, rb + i, 4);
            if ((a & 31) != (b & 31) || a / 32 && !(b / 32) || b / 32 && !(a / 32)) ok = 0;
            flags |= a, all &= a;
        } else {
            float d = fabsf(ra[i] - rb[i]), m = fabsf(ra[i]) + fabsf(rb[i]);
            if (i % 12 == 8 || i % 12 == 9) m += 100000;
            if (d > m * 2e-5f + 1e-3f) ok = 0;
        }
    S.gx = S.gy = KE[0][0] = .5f;
    KE[0][1] = .25f;
    for (int i = 0; i < 24; i++) { // the outlines
        const Corner *q[4];
        PVtx f[8], g[8] __attribute__((aligned(16)));
        int c = 4 - i % 2, w = 0;
        for (int j = 0; j < 4; j++) q[j] = &A[(i * 7 + j * 5) & 15];
        int u = outline(f, q, c, 0xff81c2f3 + i, 1),
            r = c == 4 ? vec_edges4(q, g, 0xff81c2f3 + i, KE[0]) : vec_edges3(q, g, 0xff81c2f3 + i, KE[0]);
        if (r != (c == 4 ? 0x40800000 : 0x40400000)) ok = 0;
        for (int j = 0; j < 2 * c; j++) { // (it says what is only one point twice)
            if (j & 1 && g[j].x == g[j - 1].x) continue;
            if (w >= u || g[j].c != f[w].c || g[j].z != 0 || !close_to(g[j].x, f[w].x) || !close_to(g[j].y, f[w].y))
                ok = 0;
            w++;
        }
        if (w != u) ok = 0;
    }
    { // the lamps' light
        static float in[24] __attribute__((aligned(16))), k2[KL_LAMPS + 32] __attribute__((aligned(16)));
        static PVtx a[8], b[8] __attribute__((aligned(16)));
        static const float cam[20] = {300, -290, 240, 136, 20, 25, 40, 255, 90, 80, 70, 0, 90, 6, 5, 0},
                           car[2][16] = {{.99f, .1f, .02f, .3f, -.1f, .99f, .05f, 1.2f, -.02f, -.05f, .99f, -7, 1, .9f},
                                         {.9f, 0, .43f, -3, 0, 1, 0, .4f, -.43f, 0, .9f, -15, 1, .55f}};
        int two = 2;
        memcpy(k2, KL, 28 * 4);
        memcpy(k2 + 28, cam, sizeof cam);
        memcpy(k2 + KL_LAMPS - 4, &two, 4);
        memcpy(k2 + KL_LAMPS, car, sizeof car);
        for (int r = 0; r < 12; r++) {
            for (int i = 0; i < 4; i++) {
                in[i] = RND(5), in[4 + i] = RND(1) - .3f, in[8 + i] = 3 + r * 2 + i * 3;
                in[12 + i] = RND(2), in[16 + i] = RND(.1f), in[20 + i] = 9;
            }
            c_light(in, a, 2, k2);
            vec_light(in, b, 2, k2);
            for (int i = 0; i < 8; i++) {
                for (int j = 0; j < 32; j += 8) {
                    int d = (int)(a[i].c >> j & 255) - (int)(b[i].c >> j & 255);
                    if (d < -1 || d > 1)
                        ok = 0, printf("r%d i%d j%d %08x %08x at %g %g %g\n", r, i, j, a[i].c, b[i].c, in[i & 3],
                                       in[4 + (i & 3)], in[8 + (i & 3)]);
                    if (j < 24) bright |= a[i].c >> j & 255;
                }
                if (!close_to(a[i].x, b[i].x) || !close_to(a[i].y, b[i].y) || b[i].z != 0) ok = 0;
            }
            static float side[28] __attribute__((aligned(16)));
            static const float at[16] = {-.3f, REACH, 2.6f, .42f, TAIL - NOSE, 3.6f, -.2f, 8, 256};
            memcpy(side, car[r & 1], 48);
            memcpy(side + 12, at, sizeof at);
            if (r > 5)
                for (int i = 0; i < 4; i++) in[i] += r > 8 ? 14 : -14, in[8 + i] -= r % 3 * 8;
            int x = c_reach(in, 0, 0, side), y = vec_reach(in, 0, 0, side);
            if (x != y) ok = 0, printf("r%d reach %x %x\n", r, x, y);
            sides |= x;
        }
    }
#ifdef VR_DEBUG
    {
        float least = 1e9;
        for (int i = 0; i < 16; i++)
            for (int r = 3; r < 8; r++) {
                const s16 *q = v + i * 4;
                const float *a = k + r * 4;
                float f = fabsf(q[0] * a[0] + q[1] * a[1] + q[2] * a[2] + a[3]);
                if (f < least) least = f;
            }
        float cl = 1;
        for (int i = 0; i < 12; i++) {
            float f = p[i].n[0] * n[1] + p[i].n[1] * n[2] + p[i].n[2] * n[3];
            f -= floorf(f);
            if (f > .5f) f = 1 - f;
            if (f < cl) cl = f;
        }
        printf("trial: %s, sides seen %x, nearest to a side %.0f, nearest shade %.4f, x %.2f y %.2f z %.0f turn %.1f, "
               "flags %x %x, light %x sides %x\n",
               ok ? "passed" : "FAILED", seen, least, cl, B[0].sx, B[0].sy, B[0].z, rb[8], flags, all, bright, sides);
    }
#endif
    if (ok)
        corners = (Loop *)vec_corners, shapes3 = (Loop *)vec_shapes, edges4 = vec_edges4, edges3 = vec_edges3,
        light = (Loop *)vec_light, reach = vec_reach;
    geo_vec = ok ? 2 : 0;
}

// A shape's colour number, up to four darker or three lighter by the way it faces.
INL u32 shade(const Poly *q, int sh) {
    if (!(q->how & SHADED)) return q->col;
    return (q->col + (sh < -4 ? -4 : sh > 3 ? 3 : sh)) & 255;
}
// The distance a shape is sorted by. The game marks roads and lines so that they come before what stands on them.
INL s32 distance(int how, float least, float most, float mean) {
    static const s32 on[8] = {0, 0, 0, 0x180000, 0x100000, 0x240000};
    int k = how >> 4;
    if (k == 0) return (s32)mean;
    if (k == 1) return (s32)least;
    return (s32)most + on[k & 7];
}
#define BATCH 8
static const void *list[BATCH * 5];
enum { OVER = 15, AWAY = 16, UNSEEN = 32 }; // (vec_shapes' flags)
static float rec[BATCH * 12] __attribute__((aligned(16))), K[44] __attribute__((aligned(16))),
    KN[24] __attribute__((aligned(16)));
static u32 alpha[2];
NI static void batch(int n) { // shapes wholly in front
    shapes3(list, rec, n, KN);
    if (geo_nf > GEO_FAN - BATCH || geo_nv > GEO_VTX - BATCH * 12 - 24) return;
    PVtx *v = geo_v + geo_nv;
    int i = geo_nf;
    const u32 *colour = paint;
    claim(v, BATCH * 12 + 12); // (8 each; 12 where the screen's edges cut)
    const void *const *l = list;
    for (const float *r = rec, *end = r + n * 12; r < end; l += 5, r += 12) {
        const Poly *q = l[4];
        int how = q->how, fl, m;
        memcpy(&fl, &r[7], 4);
        if (fl & (how & ONE_SIDED ? UNSEEN * 7 | AWAY : UNSEEN * 7)) continue;
        int sh = 0;
        if (how & SHADED) {
            memcpy(&sh, &r[3], 4);
            if (sh < -4) sh = -4;
            if (sh > 3) sh = 3;
        }
        u32 c = colour[q->col + sh & 255];
        if (!c) continue;
        c = c & 0xffffff | alpha[how / CLEAR & 1];
        float turn = r[9], z;
        if (UNLIKELY(nlamp && r[2] < lamp_z)) {
            geo_nf = i;
            geo_nv = v - geo_v;
            int tri = how & TRI;
            m = lit_shape((const Corner *const *)l, tri ? 3 : 4, q->col + sh & 255, c & 0xff000000,
                          distance(how, r[2], r[6], tri ? r[10] * (1 / 3.f) : r[11] * .25f), turn);
            i = geo_nf;
            v = geo_v + geo_nv;
            if (geo_nf > GEO_FAN - BATCH || geo_nv > GEO_VTX - BATCH * 12 - 24) return;
            claim(v, BATCH * 12 + 12);
            if (m) continue;
        }
        const float *k = KE[turn < 0];
        if (how & TRI) {
            m = edges3(l, v, c, k) == 0x40400000 ? 6 : outline(v, (const Corner *const *)l, 3, c, turn);
            z = r[10] * (1 / 3.f);
        } else {
            m = edges4(l, v, c, k) == 0x40800000 ? 8
                                                 : outline(v, (const Corner *const *)l, 4, c, turn); // (4 as a float)
            z = r[11] * .25f;
        }
        if (UNLIKELY(fl & OVER)) m = cut_off(v, m, fl);
        if (UNLIKELY(m < 3)) continue;
        note(i++, v, m, distance(how, r[2], r[6], z), c);
        v += m;
    }
    geo_nf = i;
    geo_nv = v - geo_v;
}
NI static void through(const Kit *k, const Poly *q, const float *m,
                       float s) { // one that reaches behind the glass: what is nearer goes
    float P[4][3];
    int np = q->how & TRI ? 3 : 4, nu = 0;
    Corner cut[8];
    const Corner *u[8];
    float z[8];
    for (int i = 0; i < np; i++) {
        const s16 *v = k->v + q->i[i] / 4;
        float X = v[0] * s, Y = v[1] * s, Z = v[2] * s;
        P[i][0] = X * m[0] + Y * m[1] + Z * m[2] + m[3];
        P[i][1] = X * m[4] + Y * m[5] + Z * m[6] + m[7];
        P[i][2] = X * m[8] + Y * m[9] + Z * m[10] + m[11];
    }
#define ADD(X, Y, Z)                                                                                                   \
    do {                                                                                                               \
        if (nu < 8) {                                                                                                  \
            float q_ = 1 / (Z);                                                                                        \
            cut[nu].sx = (X) * S.fx * q_ + S.ox;                                                                       \
            cut[nu].sy = S.oy - (Y) * S.fy * q_;                                                                       \
            cut[nu].z = (Z);                                                                                           \
            u[nu] = &cut[nu];                                                                                          \
            nu++;                                                                                                      \
        }                                                                                                              \
    } while (0)
    for (int i = 0, j = np - 1; i < np; j = i++) {
        const float *A = P[j], *B = P[i];
        int ia = A[2] > nearz, ib = B[2] > nearz;
        if (ia != ib) {
            float f = (nearz - A[2]) / (B[2] - A[2]);
            ADD(A[0] + (B[0] - A[0]) * f, A[1] + (B[1] - A[1]) * f, nearz);
        }
        if (ib) ADD(B[0], B[1], B[2]);
    }
    if (nu < 3) return;
    float turn = 0, lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, sum = 0;
    for (int i = 0, j = nu - 1; i < nu; j = i++) {
        turn += cut[j].sx * cut[i].sy - cut[i].sx * cut[j].sy;
        sum += cut[i].z;
        float c[3] = {cut[i].sx, cut[i].sy, cut[i].z};
        for (int a = 0; a < 3; a++) {
            if (c[a] < lo[a]) lo[a] = c[a];
            if (c[a] > hi[a]) hi[a] = c[a];
        }
    }
    if (q->how & ONE_SIDED && turn * KN[17] > KN[18] || hi[1] - lo[1] < KN[16] || hi[0] <= 0 || lo[0] >= KN[6] ||
        hi[1] <= -KN[5] || lo[1] >= KN[7])
        return;
    int col = shade(q, (int)floorf(q->n[0] * KN[1] + q->n[1] * KN[2] + q->n[2] * KN[3]));
    u32 c = paint[col];
    if (!c || geo_nf >= GEO_FAN || geo_nv > GEO_VTX - 32) return;
    c = c & 0xffffff | alpha[q->how / CLEAR & 1];
    if (nlamp && lo[2] < lamp_z) { // in pieces of three or four corners
        s32 dist = distance(q->how, lo[2], hi[2], sum / nu);
        for (int k = 1; k + 1 < nu; k += 2) {
            const Corner *w[4] = {u[0], u[k], u[k + 1], u[k + 2 < nu ? k + 2 : 0]};
            int n = k + 2 < nu ? 4 : 3;
            if (lit_shape(w, n, col, c & 0xff000000, dist, turn)) continue;
            if (geo_nf >= GEO_FAN || geo_nv > GEO_VTX - 32) return;
            PVtx *v = geo_v + geo_nv;
            claim(v, 24);
            int len = cut_off(v, outline(v, w, n, c, turn), 15);
            if (len < 3) continue;
            note(geo_nf++, v, len, dist, c);
            geo_nv += len;
        }
        return;
    }
    PVtx *v = geo_v + geo_nv;
    claim(v, 24);
    int len = cut_off(v, outline(v, u, nu, c, turn),
                      (lo[0] < S.gx) | (lo[1] < S.gy) << 1 | (hi[0] > KN[10]) << 2 | (hi[1] > KN[11]) << 3);
    if (len < 3) return;
    note(geo_nf++, v, len, distance(q->how, lo[2], hi[2], sum / nu), c);
    geo_nv += len;
}
static float edge_l, edge_t, edge_b, len_l, len_t,
    len_b; // the sides of the view: x = z * edge...; and how long such a side's normal is
static const float *k_for;
static float k_big, k_near;
// One model: out of view, or all its shapes to batch() and through().
NI static void model(const Scene *c, const Mod *o, const float *m) {
    const Kit *k = kit(o->ptr);
    if (!k) return;
    float s = o->big ? 2048 : 64;
    nearz = o->near;
    {
        static float longest;
        if (m != k_for || s != k_big || o->near != k_near) { // another matrix: what the loops need of it
            float big = 0;
            for (int i = 0; i < 12; i += 4) {
                float e = m[i] * m[i] + m[i + 1] * m[i + 1] + m[i + 2] * m[i + 2];
                if (e > big) big = e;
            }
            longest = s * sqrtf(big) * 1.01f;
            for (int j = 0; j < 4; j++) {
                float e = j < 3 ? s : 1, x = m[j] * e, y = m[4 + j] * e, z = m[8 + j] * e;
                K[j] = x * S.fx + z * S.ox;
                K[4 + j] = z * S.oy - y * S.fy;
                K[8 + j] = z;
                K[12 + j] = -z;
                K[16 + j] = z * edge_l + x;
                K[20 + j] = z * edge_l - x;
                K[24 + j] = z * edge_t - y;
                K[28 + j] = z * edge_b + y;
                K[32 + j] = 0;
                K[36 + j] = 1 << j;
                K[40 + j] = 0;
            }
            K[15] += o->near;
            K[40] = 16;
            KN[0] = 0;
            for (int j = 0; j < 3; j++) KN[1 + j] = -m[4 + j] * (16 / 65536.f);
            k_for = m;
            k_big = s;
            k_near = o->near;
        }
        float r = k->r * longest;
#define AT(n) (k->x * K[(n) * 4] + k->y * K[(n) * 4 + 1] + k->z * K[(n) * 4 + 2] + K[(n) * 4 + 3])
        if (AT(3) > r || AT(4) < -r * len_l || AT(5) < -r * len_l || AT(6) < -r * len_t || AT(7) < -r * len_b)
            return; // out of view: not looked into
    }
    corners(k->v, tv, (k->nv + 3) >> 2, K);
    alpha[0] = (255 * (16 - o->fade) >> 4) << 24;
    alpha[1] = (128 * (16 - o->fade) >> 4) << 24;
    int n = 0;
    const void **l = list;
    for (const Poly *q = k->p, *e = q + k->np; q < e; q++) {
        if (!((uintptr_t)q & 63)) LINE_ASK(q + 8);
        const Corner *c0 = (const Corner *)((const u8 *)tv + q->i[0]), *c1 = (const Corner *)((const u8 *)tv + q->i[1]),
                     *c2 = (const Corner *)((const u8 *)tv + q->i[2]), *c3 = (const Corner *)((const u8 *)tv + q->i[3]);
        u32 a0 = c0->c, a1 = c1->c, a2 = c2->c, a3 = c3->c;
        if (a0 & a1 & a2 & a3) continue;
        if ((a0 | a1 | a2 | a3) & BEHIND) {
            if (n) batch(n), n = 0, l = list;
            through(k, q, m, s);
            continue;
        }
        l[0] = c0;
        l[1] = c1;
        l[2] = c2;
        l[3] = c3;
        l[4] = q;
        l += 5;
        if (++n == BATCH) batch(n), n = 0, l = list;
    }
    if (n) batch(n);
}

// ---- the lamps themselves: triangles added to the picture once their car is drawn
static float shine[3];
static void lit(const PVtx *p, int n) { // (z: how bright)
    PVtx v[24];
    memcpy(v, p, n * sizeof *v);
    n = trim(v, n, 0, 0, 0);
    if (n) n = trim(v, n, 0, G->w, 1);
    if (n) n = trim(v, n, 1, 0, 0);
    if (n) n = trim(v, n, 1, G->h, 1);
    for (int i = 2; i < n && lit_n + 3 <= GEO_LIT; i++)
        for (int k = 0; k < 3; k++) {
            const PVtx *q = &v[k ? i - 2 + k : 0];
            PVtx *o = &geo_lv[lit_n++];
            o->x = q->x;
            o->y = q->y;
            o->z = 0;
            o->c = (u32)(shine[0] * q->z) | (u32)(shine[1] * q->z) << 8 | (u32)(shine[2] * q->z) << 16 | 0xff000000;
        }
}
static int spot(const Lamp *L, PVtx *o, float x, float y, float z,
                float level) { // a point of the car's space on the screen
    const float *m = L->m;
    float X = m[0] * x + m[1] * y + m[2] * z + m[3], Y = m[4] * x + m[5] * y + m[6] * z + m[7],
          Z = m[8] * x + m[9] * y + m[10] * z + m[11];
    if (Z < .3f) return 0;
    float q = 1 / Z;
    o->x = X * S.fx * q + S.ox;
    o->y = S.oy - Y * S.fy * q;
    o->z = level;
    return 1;
}
static void halo(const Lamp *L, float x, float y, float z, float r, float level, float red, float green, float blue) {
    PVtx c, v[3];
    if (level <= 0 || !spot(L, &c, x, y, z, level > 1 ? 1 : level)) return;
    float Z = L->m[8] * x + L->m[9] * y + L->m[10] * z + L->m[11], R = r * S.fx / Z, k = S.fy / S.fx;
    float most = 60 * G->sx, least = 1.2f * G->sx;
    if (R > most) R = most;
    if (R < least) R = least;
    shine[0] = red;
    shine[1] = green;
    shine[2] = blue;
    int n = R > 12 * G->sx ? 14 : 8;
    static const float co[2][15] = {{1, .7071068f, 0, -.7071068f, -1, -.7071068f, 0, .7071068f, 1},
                                    {1, .9009689f, .6234898f, .2225209f, -.2225209f, -.6234898f, -.9009689f, -1,
                                     -.9009689f, -.6234898f, -.2225209f, .2225209f, .6234898f, .9009689f, 1}},
                       si[2][15] = {{0, .7071068f, 1, .7071068f, 0, -.7071068f, -1, -.7071068f, 0},
                                    {0, .4338837f, .7818315f, .9749279f, .9749279f, .7818315f, .4338837f, 0, -.4338837f,
                                     -.7818315f, -.9749279f, -.9749279f, -.7818315f, -.4338837f, 0}};
    int w = n == 14;
    for (int i = 0; i < n; i++) {
        v[0] = c;
        v[1] = (PVtx){0, c.x + co[w][i] * R, c.y + si[w][i] * R * k, 0};
        v[2] = (PVtx){0, c.x + co[w][i + 1] * R, c.y + si[w][i + 1] * R * k, 0};
        lit(v, 3);
    }
}
static void lamps(void) {
    geo_nl = lit_n = 0;
    for (int i = nlamp - 1; i >= 0; i--) { // (far to near, as the shapes)
        const Lamp *L = &lamp[i];
        const float *m = L->m;
        int from = lit_n;
        float d = sqrtf(m[3] * m[3] + m[7] * m[7] + m[11] * m[11]),
              see = d > .1f ? (m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / d : 1;
        float out = (d - 1.7f); // (from inside it: none)
        if (out > 1) out = 1;
        if (out <= 0) continue;
        if (see > .05f) { // its back is towards the camera
            float s = see * 1.4f, b = L->brake, base = L->on ? .6f : 0;
            if (s > 1) s = 1;
            s *= out;
            if (base + b < .05f) continue;
            static const float tail_[4][2] = {{.906f, .555f}, {.463f, .523f}, {.529f, .461f}, {.910f, .461f}};
            PVtx q[4];
            for (int k = -1; k <= 1; k += 2) {
                int n = 0;
                shine[0] = 255;
                shine[1] = 40 + 60 * b;
                shine[2] = 24 + 30 * b;
                float lv = s * (L->on ? .85f + .15f * b : b);
                for (int j = 0; j < 4; j++) n += spot(L, &q[j], k * tail_[j][0], tail_[j][1], TAIL + .1f, lv);
                if (n == 4 && d < 60) lit(q, 4);
                halo(L, k * .69f, .508f, TAIL + .1f, .5f + .2f * b, s * (base + b) * .62f, 200, 20, 11);
                if (b > 0) halo(L, k * .69f, .508f, TAIL + .1f, .2f, s * b * .7f, 230, 90, 60);
            }
        } else if (see < -.05f && L->on) {
            float s = -see * 1.6f, dazzle = see < -.8f ? (-see - .8f) * 5 : 0;
            if (s > 1) s = 1;
            s *= out;
            for (int k = -1; k <= 1; k += 2) {
                halo(L, k * .79f, .33f, NOSE - .1f, .9f + .8f * dazzle, s * .45f, 235, 215, 165);
                halo(L, k * .79f, .33f, NOSE - .1f, .22f, s, 255, 246, 220);
            }
        }
        if (lit_n > from && geo_nl < GEO_LITS) {
            float reach = fabsf(m[10]) * 2.3f + fabsf(m[8]) + .13f;
            s32 z = (s32)((m[11] - reach) * 64000);
            int b = bucket(z < 0 ? 0 : z);
            if (geo_nl && geo_lit[geo_nl - 1].b < b) b = geo_lit[geo_nl - 1].b;
            geo_lit[geo_nl++] = (GLit){b, from, lit_n - from, 0};
        }
    }
}
// The fans far to near, those as far as each other in the order they came: a radix sort, twice six bits.
static void order(void) {
    static u32 half[GEO_FAN];
    u16 low[64] = {0}, high[64] = {0};
    const u16 *key = geo_key, *end = key + geo_nf;
    for (const u16 *k = key; k < end; k++) low[*k & 63]++, high[*k >> 6 & 63]++;
    for (int i = 0, a = 0, b = 0; i < 64; i++) {
        int c = low[i], d = high[i];
        low[i] = a, high[i] = b;
        a += c, b += d;
    }
    u32 n = 0;
    for (const u16 *k = key; k < end; k++) {
        u16 *at = &low[*k & 63];
        half[(*at)++] = n++ | (u32)*k << 16;
    }
    for (const u32 *k = half, *e = k + n; k < e; k++) {
        u16 *at = &high[*k >> 22 & 63];
        geo_order[(*at)++] = (u16)*k;
    }
}
// Everything solid in a race's picture, t of the way from the step before (0) to this one (1), into geo_v, geo_fan
// and geo_order.
void geo_build(float t, const GView *g, const u32 *colours) {
    geo_nf = geo_nv = geo_smooth = 0;
    fresh = (u8 *)geo_v;
    paint = colours;
    if (!cur) return;
    G = g;
    Scene *b = cur, *a = prev;
    static float mm[NMTX][12];
    if (!joined) t = 1;
    focal = b->focal;
    if (t < 1) focal = a->focal + (b->focal - a->focal) * t;
    if (geo_vec == 1) vec_try();
    if (room_full) {
        memset(kits, 0, sizeof kits);
        nkits = room_full = 0;
        room_at = room ? (u8 *)(((uintptr_t)room + 15) & ~(uintptr_t)15) : 0;
    }
    S.fx = focal * g->sx;
    S.fy = focal * g->sy;
    S.ox = 160 * g->sx;
    S.oy = (113 - g->y0) * g->sy;
    S.gx = .5f * g->sx;
    S.gy = .5f * g->sy;
    KE[0][0] = S.gx;
    KE[1][0] = -S.gx;
    KE[0][1] = KE[1][1] = S.gy * .5f;
    S.w = g->w;
    S.h = g->h;
    {
        const float k[20] = {0,
                             (g->y0 - 16) * g->sy,
                             g->w,
                             (208 - g->y0) * g->sy,
                             -S.gx,
                             -S.gy,
                             g->w - S.gx,
                             g->h - S.gy,
                             1,
                             2,
                             4,
                             8,
                             .499f * g->sy,
                             b->mirror ? -1 : 1,
                             -.5f * g->sx * g->sy,
                             0,
                             1,
                             32,
                             32,
                             16}; // (as vec_shapes has them)
        memcpy(KN + 4, k, sizeof k);
    }
    k_for = 0;
    edge_l = 161 / focal;
    edge_t = 98 / focal;
    edge_b = 96 / focal;
    len_l = sqrtf(1 + edge_l * edge_l);
    len_t = sqrtf(1 + edge_t * edge_t);
    len_b = sqrtf(1 + edge_b * edge_b); // (16 to 208, 113 the middle)
    for (int i = 0; i < b->nm; i++) {
        const float *n = b->m[i].m;
        if (t >= 1 || b->m[i].from < 0) {
            memcpy(mm[i], n, 48);
            continue;
        }
        const float *p = a->m[b->m[i].from].m;
        for (int k = 0; k < 12; k++) mm[i][k] = b->m[i].spin && k % 4 != 3 ? n[k] : p[k] + (n[k] - p[k]) * t;
    }
    lamps_find(b, mm);
    for (int cpu = 1; cpu >= 0; cpu--)
        for (int i = 0; i < b->n; i++)
            if (b->o[i].cpu == cpu) { // (the slave's first within a distance)
                owner = nlamp ? owner_of(b->m[b->o[i].mtx].slot) : 0;
                model(b, &b->o[i], mm[b->o[i].mtx]);
            }
    order();
    lamps();
}

#ifdef VR_DEBUG
void geo_dump(void) {
    if (!cur) return;
    for (int i = 0; i < cur->nm; i++) {
        const Mtx *m = &cur->m[i];
        printf("mtx %2d slot %07x at %9.0f %9.0f %9.0f  fwd %5.2f %5.2f %5.2f models", i, m->slot, m->m[3], m->m[7],
               m->m[11], m->m[2], m->m[6], m->m[10]);
        int n = 0;
        for (int k = 0; k < cur->n; k++)
            if (cur->o[k].mtx == i && n++ < 6) printf(" %07x%s", cur->o[k].ptr, cur->o[k].big ? "b" : "");
        printf(" (%d)\n", n);
    }
}
#endif
