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
#define NI __attribute__((noinline))
GVtx geo_v[GEO_VTX] __attribute__((aligned(64)));
GFan geo_fan[GEO_FAN];
int geo_nv, geo_nf;
GAt geo_at[GEO_BUCKET] __attribute__((aligned(64)));
int geo_far = 0x7000000, geo_most;

// ---- gathering: instead of working a model out, the translated code leaves its name and its matrix here
#define NMTX 96
#define NMOD 384
typedef struct {
    float m[12];
    u32 slot;
    s16 from;
    u8 spin;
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
    int x0, z0;
    if (geo_far > 0xff0000 && t >= 0x95c000 && t <= 0x961000) {
        t = t - 0x900000 + 0x100000;
        float cx = -(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]) / 2048,
              cz = -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / 2048; // where the camera is
        geo_most = 0;
        x0 = (int)floorf(cx / 2048) + 16;
        z0 = 15 - (int)floorf(cz / 2048);
        int R = geo_far / 0x400000 * 3 / 2 + 1;
        if (R > 31) R = 31;
        for (int r = z0 - R; r <= z0 + R; r++)
            for (int q = x0 - R; q <= x0 + R; q++) {
                if (r < 0 || r > 31 || q < 0 || q > 31 || n >= 256) continue;
                u32 p = m32(rom, t + (r * 32 + q) * 4);
                if (p == empty || p >> 24 != 0x22) continue;
                float dx = ((q - 16 + .5f) * 2048 - cx) * 2048, dz = ((15 - r + .5f) * 2048 - cz) * 2048,
                      z = m[8] * dx + m[10] * dz, x = m[0] * dx + m[2] * dz;
                if (z < -0x300000 || z > geo_far || fabsf(x) > (z > 0 ? z : 0) * (170 / 112.f) + 0x300000) continue;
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
    int k = 0;
    while (k < c->nm && c->m[k].slot != slot) k++;
    if (k == c->nm) {
        if (k == NMTX) return 0;
        fresh = 1;
        c->nm++;
        Mtx *m = &c->m[k];
        m->slot = slot;
        m->from = -1;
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
        o[7] = 0;
        o[8] = (b->sx - a->sx) * (c->sy - b->sy) - (b->sy - a->sy) * (c->sx - b->sx);
        o[9] = (c->sx - a->sx) * (d->sy - b->sy) - (c->sy - a->sy) * (d->sx - b->sx);
        o[10] = a->z + b->z + c->z;
        o[11] = o[10] + d->z;
    }
}
#ifdef PSP
Loop vec_corners, vec_shapes;
#else
Loop vec_corners_c, vec_shapes_c;
#define vec_corners vec_corners_c
#define vec_shapes vec_shapes_c
#endif
static Loop *corners = c_corners, *shapes3 = c_shapes;
int geo_vec = 1; // geo_vec: 1 try it, 2 in use, 0 not
// Equal but for rounding.
static int close_to(float a, float b) {
    float d = fabsf(a - b), m = fabsf(a) + fabsf(b);
    return d <= m * 2e-5f + 1e-3f;
}
static void vec_try(void) { // does the vector unit say what C says?
    static s16 v[16 * 4] __attribute__((aligned(16)));
    static Corner A[16] __attribute__((aligned(16))), B[16] __attribute__((aligned(16)));
    static float k[44] __attribute__((aligned(16))), n[4] __attribute__((aligned(16))),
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
    int seen = 0;
    for (int i = 0; i < 16; i++) {
        seen |= A[i].c;
        if (A[i].c != B[i].c || !close_to(A[i].sx, B[i].sx) || !close_to(A[i].sy, B[i].sy) || !close_to(A[i].z, B[i].z))
            ok = 0;
    }
    n[0] = 0;
    n[1] = .011f;
    n[2] = -.007f;
    n[3] = .003f;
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
        } else if (i % 12 != 7) {
            float d = fabsf(ra[i] - rb[i]), m = fabsf(ra[i]) + fabsf(rb[i]);
            if (i % 12 == 8 || i % 12 == 9) m += 100000;
            if (d > m * 2e-5f + 1e-3f) ok = 0;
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
        printf("trial: %s, sides seen %x, nearest to a side %.0f, nearest shade %.4f, x %.2f y %.2f z %.0f turn %.1f\n",
               ok ? "passed" : "FAILED", seen, least, cl, B[0].sx, B[0].sy, B[0].z, rb[8]);
    }
#endif
    if (ok) corners = vec_corners, shapes3 = vec_shapes;
    geo_vec = ok ? 2 : 0;
}

static const GView *G;
static float focal, nearz;
static struct {
    float fx, fy, ox, oy, gx, gy, w, h, least, turn, y0, y1;
} S; // from the camera to the screen, and the screen's sides
static int trim(GVtx *v, int n, int axis, float at,
                int less) { // a convex outline against one edge of the screen, in place
    GVtx t[24];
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
// A distance as a place in geo_at. As fine as the original's within the four squares it draws, coarser beyond.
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
// One shape: n corners, `turn` which way round, lo and hi the box around it. The original fills every dot its edges
// touch: half a dot more all round, here.
NI static void shape(const Corner *const *p, int n, u32 col, u32 alpha, s32 depth, float turn, const float *lo,
                     const float *hi) {
    if (geo_nf >= GEO_FAN || geo_nv > GEO_VTX - 24 || hi[0] <= 0 || lo[0] >= S.w || hi[1] <= S.y0 || lo[1] >= S.y1)
        return;
    GVtx *v = &geo_v[geo_nv], *o = v;
    const float gx = S.gx, gy = S.gy;
#define PUT(X, Y) (o->x = (X), o->y = (Y), o->z = 0, o++)
#define TURN(X, Y, in, out)                                                                                            \
    do {                                                                                                               \
        if (in > 0) {                                                                                                  \
            if (out > 0)                                                                                               \
                PUT(X + gx, Y);                                                                                        \
            else {                                                                                                     \
                float y_ = Y + gy;                                                                                     \
                PUT(X + gx, y_);                                                                                       \
                PUT(X - gx, y_);                                                                                       \
            }                                                                                                          \
        } else if (out < 0)                                                                                            \
            PUT(X - gx, Y);                                                                                            \
        else {                                                                                                         \
            float y_ = Y - gy;                                                                                         \
            PUT(X - gx, y_);                                                                                           \
            PUT(X + gx, y_);                                                                                           \
        }                                                                                                              \
    } while (0)
    if (n <= 4) {                                                // nearly all: three or four corners, no level edge
        const Corner *a = p[0], *b = p[1], *c = p[2], *e = p[3]; // (e: only looked at when there are four)
        if (turn < 0) {
            const Corner *t = b;
            if (n == 3)
                b = c, c = t;
            else
                b = e, e = t;
        } // clockwise
        float ax = a->sx, ay = a->sy, bx = b->sx, by = b->sy, cx = c->sx, cy = c->sy, ex, ey;
        s32 ab, bc, ce, ea;
        if (n == 3) {
            ab = sign_of(by - ay);
            bc = sign_of(cy - by);
            ea = sign_of(ay - cy);
            if (!ab || !bc || !ea) goto any;
            TURN(ax, ay, ea, ab);
            TURN(bx, by, ab, bc);
            TURN(cx, cy, bc, ea);
        } else {
            ex = e->sx;
            ey = e->sy;
            ab = sign_of(by - ay);
            bc = sign_of(cy - by);
            ce = sign_of(ey - cy);
            ea = sign_of(ay - ey);
            if (!ab || !bc || !ce || !ea) goto any;
            TURN(ax, ay, ea, ab);
            TURN(bx, by, ab, bc);
            TURN(cx, cy, bc, ce);
            TURN(ex, ey, ce, ea);
        }
        goto done;
    }
any:
    {
        float x[8], y[8];
        s32 d[8];
        int m = 0;
        if (turn >= 0)
            for (int i = 0; i < n; i++) {
                float X = p[i]->sx, Y = p[i]->sy;
                if (m && X == x[m - 1] && Y == y[m - 1]) continue;
                x[m] = X;
                y[m] = Y;
                m++;
            } // clockwise
        else
            for (int i = n - 1; i >= 0; i--) {
                float X = p[i]->sx, Y = p[i]->sy;
                if (m && X == x[m - 1] && Y == y[m - 1]) continue;
                x[m] = X;
                y[m] = Y;
                m++;
            }
        while (m > 1 && x[m - 1] == x[0] && y[m - 1] == y[0]) m--;
        if (m < 2) return;
        for (int i = 0; i + 1 < m; i++) d[i] = sign_of(y[i + 1] - y[i]);
        d[m - 1] = sign_of(y[0] - y[m - 1]);
        s32 in = d[m - 1];
        for (int i = 0; i < m; i++) {
            s32 out = d[i];
            float X = x[i], Y = y[i];
            if (in && out)
                TURN(X, Y, in, out);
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
    }
done:
    n = o - v;
    if (lo[0] < gx) n = trim(v, n, 0, 0, 0);
    if (hi[0] > S.w - gx && n) n = trim(v, n, 0, S.w, 1);
    if (lo[1] < gy && n) n = trim(v, n, 1, 0, 0);
    if (hi[1] > S.h - gy && n) n = trim(v, n, 1, S.h, 1);
    if (n < 3) return;
    int b = bucket(depth);
    GFan *f = &geo_fan[geo_nf];
    f->v = geo_nv;
    f->n = n;
    f->col = col;
    f->a = alpha;
    f->next = 0xffff;
    GAt *h = &geo_at[b];
    if (h->first == 0xffff)
        h->first = geo_nf;
    else
        geo_fan[h->last].next = geo_nf;
    h->last = geo_nf;
    geo_nf++;
    geo_nv += n;
}
// A shape's colour number, up to four darker or three lighter by the way it faces.
INL u32 shade(const Poly *q, int sh) {
    if (!(q->how & SHADED)) return q->col;
    return (q->col + (sh < -4 ? -4 : sh > 3 ? 3 : sh)) & 255;
}
// The distance a shape is sorted by. The game marks roads and lines so that they come before what stands on them.
INL s32 distance(int how, float least, float most, float mean) {
    switch (how >> 4) {
    case 0: return (s32)mean;
    case 1: return (s32)least;
    case 4: return (s32)most + 0x100000;
    case 3: return (s32)most + 0x180000;
    case 5: return (s32)most + 0x240000;
    default: return (s32)most;
    }
}
#define BATCH 8
static const void *list[BATCH * 5];
static float rec[BATCH * 12] __attribute__((aligned(16))), K[44] __attribute__((aligned(16))),
    KN[4] __attribute__((aligned(16)));
static float sign;
static u32 alpha[2];
NI static void batch(int n) { // shapes wholly in front
    shapes3(list, rec, n, KN);
    const void *const *l = list;
    const float *r = rec;
    for (; n; n--, l += 5, r += 12) {
        if (r[5] - r[1] < S.least) continue; // less than half a dot high: nothing to see (most of what is far off)
        const Poly *q = l[4];
        int how = q->how, sh;
        if (how & ONE_SIDED && r[8] * sign > S.turn) continue;
        memcpy(&sh, &r[3], 4);
        shape((const Corner *const *)l, how & TRI ? 3 : 4, shade(q, sh), alpha[how / CLEAR & 1],
              distance(how, r[2], r[6], how & TRI ? r[10] * (1 / 3.f) : r[11] * .25f), r[9], r, r + 4);
    }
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
    if (q->how & ONE_SIDED && turn * sign > S.turn || hi[1] - lo[1] < S.least) return;
    shape(u, nu, shade(q, (int)floorf(q->n[0] * KN[1] + q->n[1] * KN[2] + q->n[2] * KN[3])), alpha[q->how / CLEAR & 1],
          distance(q->how, lo[2], hi[2], sum / nu), turn, lo, hi);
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
    alpha[0] = 255 * (16 - o->fade) >> 4;
    alpha[1] = 128 * (16 - o->fade) >> 4;
    sign = c->mirror ? -1 : 1;
    int n = 0;
    const void **l = list;
    for (const Poly *q = k->p, *e = q + k->np; q < e; q++) {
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

// ---- shapes over the shapes. (A metre is 1000 of the models' units, the ground is at height 0.)
#define CAR 0x600ca30u
PVtx geo_lv[GEO_LIT];
GLit geo_lit[4];
int geo_nl, geo_lamps;
static int lit_n;
int lamps_can(void) { return opt_time == NIGHT && m8(ram68, 0xc8c9) == 2; }
static const float *car;
static float shine[3];
static int spot(GVtx *o, float x, float y, float z,
                float level) { // a point of the car's space on the screen (o->z: how bright)
    float X = car[0] * x + car[1] * y + car[2] * z + car[3], Y = car[4] * x + car[5] * y + car[6] * z + car[7],
          Z = car[8] * x + car[9] * y + car[10] * z + car[11];
    if (Z < 8192) return 0;
    float q = focal / Z;
    o->x = (X * q + 160) * G->sx;
    o->y = (113 - Y * q - G->y0) * G->sy;
    o->z = level;
    return 1;
}
static void lit(const GVtx *p, int n) {
    GVtx v[24];
    memcpy(v, p, n * sizeof *v);
    n = trim(v, n, 0, 0, 0);
    if (n) n = trim(v, n, 0, G->w, 1);
    if (n) n = trim(v, n, 1, 0, 0);
    if (n) n = trim(v, n, 1, G->h, 1);
    for (int i = 2; i < n && lit_n + 3 <= GEO_LIT; i++)
        for (int k = 0; k < 3; k++) {
            const GVtx *q = &v[k ? i - 2 + k : 0];
            PVtx *o = &geo_lv[lit_n++];
            o->x = q->x;
            o->y = q->y;
            o->z = 0;
            o->c = (u32)(shine[0] * q->z) | (u32)(shine[1] * q->z) << 8 | (u32)(shine[2] * q->z) << 16 | 0xff000000;
        }
}
static void lit_end(int b, int from, int mul) {
    if (lit_n > from) geo_lit[geo_nl++] = (GLit){b, from, lit_n - from, mul};
}
static void halo(float x, float y, float z, float r, float level) {
    GVtx c, v[3];
    if (level <= 0 || !spot(&c, x, y, z, level)) return;
    float Z = car[8] * x + car[9] * y + car[10] * z + car[11], R = r * 64 * focal / Z;
    if (R > 60) R = 60;
    for (int i = 0; i < 14; i++) {
        float a = i * (6.2831853f / 14), e = (i + 1) * (6.2831853f / 14);
        v[0] = c;
        v[1] = (GVtx){c.x + cosf(a) * R * G->sx, c.y + sinf(a) * R * G->sy, 0};
        v[2] = (GVtx){c.x + cosf(e) * R * G->sx, c.y + sinf(e) * R * G->sy, 0};
        lit(v, 3);
    }
}
static float beam(float x, float z) {
    float sum = 0, w = 1 + .27f * z, far = 1 - z / 120;
    for (int k = -1; k <= 1; k += 2) {
        float d = (x - .8f * k) / w;
        d = 1 - d * d;
        if (d > 0) sum += d * d;
    }
    sum *= far * sqrtf(far) * (z < 3 ? .35f + z * .217f : 1);
    return sum > 1 ? 1 : sum;
}
static void lamps(const Scene *b, float (*mm)[12]) {
    geo_nl = lit_n = 0;
    if (!geo_lamps || !lamps_can()) return;
    int k = 0;
    while (k < b->nm && b->m[k].slot != CAR) k++;
    if (k == b->nm) return;
    static float m[12];
    memcpy(m, mm[k], sizeof m);
    for (int i = 0; i < 12; i++)
        if (i % 4 != 3) m[i] *= 64;
    car = m;
    float reach = fabsf(m[10]) * 2300 + fabsf(m[8]) * 1000, d = sqrtf(m[3] * m[3] + m[7] * m[7] + m[11] * m[11]) * 64,
          see = d > 0 ? (m[2] * m[3] + m[6] * m[7] + m[10] * m[11]) / d
                      : 1; // 1: right behind the car, -1: right in front
    // on the ground ahead: under the car, over everything further on
    enum { ROWS_ = 11, COLS = 11 };
    static const float row[ROWS_] = {.1f, 1.5f, 4, 8, 14, 22, 32, 45, 63, 87, 120};
    static GVtx v[ROWS_][COLS];
    static u8 ok[ROWS_][COLS];
    int from = 0;
    shine[0] = 232;
    shine[1] = 176;
    shine[2] = 58;
    for (int r = 0; r < ROWS_; r++)
        for (int c = 0; c < COLS; c++) {
            float z = row[r], x = (c - (COLS - 1) / 2) * (1.85f + .275f * z) / ((COLS - 1) / 2);
            ok[r][c] = spot(&v[r][c], x * 1000, 0, 2250 + z * 1000, beam(x, z));
        }
    for (int r = 0; r + 1 < ROWS_; r++)
        for (int c = 0; c + 1 < COLS; c++)
            if (ok[r][c] && ok[r][c + 1] && ok[r + 1][c] && ok[r + 1][c + 1]) {
                GVtx q[4] = {v[r][c], v[r][c + 1], v[r + 1][c + 1], v[r + 1][c]};
                if (q[0].z + q[1].z + q[2].z + q[3].z > .01f) lit(q, 4);
            }
    lit_end(bucket((s32)(m[11] + reach + 0x4000)), from, 2);
    from = lit_n;
    float out = (d / 64 - 110000) / 60000;
    if (out > 1) out = 1;
    if (out <= 0) return;
    if (see > .05f) {
        float s = see * 1.4f;
        if (s > 1) s = 1;
        s *= out;
        static const s16 tail_[4][2] = {{906, 555}, {463, 523}, {529, 461}, {910, 461}};
        GVtx q[4];
        for (int k = -1; k <= 1; k += 2) {
            int n = 0;
            shine[0] = 255;
            shine[1] = 40;
            shine[2] = 24;
            for (int i = 0; i < 4; i++) n += spot(&q[i], k * tail_[i][0], tail_[i][1], -1845, s);
            if (n == 4) lit(q, 4);
            shine[0] = 190;
            shine[1] = 18;
            shine[2] = 10;
            halo(k * 690, 508, -1850, 520, s * .6f);
        }
    } else if (see < -.05f) {
        float s = -see * 1.6f;
        if (s > 1) s = 1;
        s *= out;
        shine[0] = 255;
        shine[1] = 240;
        shine[2] = 190;
        for (int k = -1; k <= 1; k += 2) halo(k * 790, 330, 1850, 230, s), halo(k * 790, 330, 1850, 1000, s * .55f);
    }
    s32 z = (s32)(m[11] - reach - 0x2000);
    lit_end(bucket(z < 0 ? 0 : z), from, 0);
}
// Everything solid in a race's picture, t of the way from the step before (0) to this one (1), into geo_v, geo_fan
// and geo_at.
void geo_build(float t, const GView *g) {
    geo_nf = geo_nv = 0;
    memset(geo_at, 0xff, sizeof geo_at);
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
    S.w = g->w;
    S.h = g->h;
    S.least = .499f * g->sy;
    S.turn = -.5f * g->sx * g->sy;
    S.y0 = (16 - g->y0) * g->sy;
    S.y1 = (208 - g->y0) * g->sy;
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
    for (int cpu = 1; cpu >= 0; cpu--)
        for (int i = 0; i < b->n; i++)
            if (b->o[i].cpu == cpu) model(b, &b->o[i], mm[b->o[i].mtx]); // (the slave's first within a distance)
    lamps(b, mm);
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
