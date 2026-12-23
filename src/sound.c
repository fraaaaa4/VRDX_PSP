// The sound chips, played from the registers the game's own driver writes: FM (YM2612, the parts the game uses), PSG
// (SN76489), the drum samples the little Z80 program plays, and the 32X's PWM (the voice at the start).
#include <math.h>
#include "hw.h"
#include "sound.h"

// ================================================================ FM
#define EG_MAX 1023
enum { OFF, REL, SUS, DEC, ATT };
typedef struct {
    u32 ph, inc;
    s32 lv, tl;
    u32 sl;
    u8 st, ar, dr, sr, rr, ks, mul, dt, key, mul2;
    u8 rate[5], sh[5];
} Op;
typedef struct {
    Op op[4];
    u32 fnum;
    u8 blk, kc, alg, fb, pan, dirty;
    s32 o1, o0, mem;
} Ch;
static Ch ch[6];
static u32 egc;
static int egt;
static u8 fhi[2];
static s16 sint[1024];
static u16 gain[EG_MAX + 1]; // a sine and, by attenuation (3/32 dB steps), what it is multiplied by
static const u8 egi[5][4][8] = {
    {{0, 1, 0, 1, 0, 1, 0, 1}, {0, 1, 0, 1, 1, 1, 0, 1}, {0, 1, 1, 1, 0, 1, 1, 1}, {0, 1, 1, 1, 1, 1, 1, 1}},
    {{1, 1, 1, 1, 1, 1, 1, 1}, {1, 1, 1, 2, 1, 1, 1, 2}, {1, 2, 1, 2, 1, 2, 1, 2}, {1, 2, 2, 2, 1, 2, 2, 2}},
    {{2, 2, 2, 2, 2, 2, 2, 2}, {2, 2, 2, 4, 2, 2, 2, 4}, {2, 4, 2, 4, 2, 4, 2, 4}, {2, 4, 4, 4, 2, 4, 4, 4}},
    {{4, 4, 4, 4, 4, 4, 4, 4}, {4, 4, 4, 8, 4, 4, 4, 8}, {4, 8, 4, 8, 4, 8, 4, 8}, {4, 8, 8, 8, 4, 8, 8, 8}},
    {{8, 8, 8, 8, 8, 8, 8, 8}, {8, 8, 8, 8, 8, 8, 8, 8}, {8, 8, 8, 8, 8, 8, 8, 8}, {8, 8, 8, 8, 8, 8, 8, 8}}};
static const u8 dtt[4][32] = {
    {0},
    {0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5, 6, 6, 7, 8, 8, 8, 8},
    {1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5, 6, 6, 7, 8, 8, 9, 10, 11, 12, 13, 14, 16, 16, 16, 16},
    {2, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5, 5, 6, 6, 7, 8, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 20, 22, 22, 22, 22}};
// The sine and the attenuation table.
static void fm_init(void) {
    for (int i = 0; i < 1024; i++) sint[i] = (s16)lrint(sin((2 * i + 1) * M_PI / 1024) * 32767);
    for (int i = 0; i <= EG_MAX; i++)
        gain[i] = i > 831 ? 0 : (u16)lrint(8168 * pow(2, -i / 64.0)); // (as the chip, silent below 1/8192)
    for (int c = 0; c < 6; c++) {
        ch[c].pan = 0xc0;
        for (int o = 0; o < 4; o++) ch[c].op[o].lv = EG_MAX, ch[c].op[o].st = OFF, ch[c].op[o].rr = 1;
        ch[c].dirty = 1;
    }
}
// What follows from a channel's registers: frequencies and envelope rates.
static void ch_update(Ch *c) {
    c->dirty = 0;
    for (int o = 0; o < 4; o++) {
        Op *p = &c->op[o];
        u32 b = (c->fnum << c->blk) >> 1;
        s32 d = dtt[p->dt & 3][c->kc];
        if (p->dt & 4) d = -d;
        b = (b + d) & 0x1ffff;
        p->inc = p->mul ? b * p->mul : b >> 1;
        int k = c->kc >> (3 - p->ks);
        const u8 r[5] = {0, p->rr, p->sr, p->dr, p->ar};
        for (int s = 1; s < 5; s++) {
            int v = r[s] ? 2 * r[s] + k : 0;
            if (v > 63) v = 63;
            p->rate[s] = v;
            p->sh[s] = v < 48 ? 11 - (v >> 2) : 0;
        }
    }
}
static void key(Op *p, int on, Ch *c) {
    if (on && !p->key) {
        if (c->dirty) ch_update(c);
        p->ph = 0;
        p->st = ATT;
        if (p->rate[ATT] >= 62) {
            p->lv = 0;
            p->st = p->sl ? DEC : SUS;
        }
    } else if (!on && p->key && p->st > REL)
        p->st = REL;
    p->key = on;
}
// A write to an FM register.
static void ym_reg(int port, u32 r, u32 v) {
    static const u8 om[4] = {0, 2, 1, 3};
    if (r == 0x28) {
        int c = v & 3;
        if (c == 3) return;
        c += v & 4 ? 3 : 0;
        for (int o = 0; o < 4; o++) key(&ch[c].op[o], v >> (4 + o) & 1, &ch[c]);
        return;
    }
    if (r < 0x30) {
        if (r == 0x2b) snd.dac_on = v >> 7;
        return;
    }
    int c = r & 3;
    if (c == 3) return;
    c += port * 3;
    Ch *q = &ch[c];
    Op *p = &q->op[om[r >> 2 & 3]];
    switch (r >> 4) {
    case 3:
        p->mul = v & 15;
        p->dt = v >> 4 & 7;
        q->dirty = 1;
        break;
    case 4: p->tl = (v & 127) << 3; break;
    case 5:
        p->ar = v & 31;
        p->ks = v >> 6;
        q->dirty = 1;
        break;
    case 6:
        p->dr = v & 31;
        q->dirty = 1;
        break;
    case 7:
        p->sr = v & 31;
        q->dirty = 1;
        break;
    case 8:
        p->rr = (v & 15) * 2 + 1;
        p->sl = (v >> 4) == 15 ? 31 << 5 : (v >> 4) << 5;
        q->dirty = 1;
        break;
    case 10:
        if ((r & 0xc) == 4)
            fhi[port] = v & 0x3f;
        else if ((r & 0xc) == 0) {
            q->fnum = (fhi[port] & 7) << 8 | v;
            q->blk = fhi[port] >> 3;
            u32 f = q->fnum, n4 = f >> 10 & 1, m = f >> 7 & 7;
            q->kc = q->blk << 2 | n4 << 1 | (n4 ? m != 0 : m == 7);
            q->dirty = 1;
        }
        break;
    case 11:
        if ((r & 0xc) == 0) {
            q->alg = v & 7;
            q->fb = v >> 3 & 7;
        } else if ((r & 0xc) == 4)
            q->pan = v & 0xc0;
        break;
    }
}
// One step of an operator's envelope.
INL void eg(Op *p) {
    int s = p->st;
    if (s == OFF) return;
    u32 sh = p->sh[s], c = egc;
    if (c & ((1u << sh) - 1)) return;
    int r = p->rate[s];
    if (r < 2) return;
    int k = egi[r < 48 ? 0 : (r >> 2) - 11][r & 3][(c >> sh) & 7];
    switch (s) {
    case ATT:
        if (r < 62) p->lv += (~p->lv * k) >> 4;
        if (p->lv <= 0) {
            p->lv = 0;
            p->st = p->sl ? DEC : SUS;
        }
        break;
    case DEC:
        p->lv += k;
        if ((u32)p->lv >= p->sl) p->st = SUS;
        break;
    case SUS:
        p->lv += k;
        if (p->lv >= EG_MAX) p->lv = EG_MAX, p->st = SUS;
        break;
    case REL:
        p->lv += k;
        if (p->lv >= EG_MAX) p->lv = EG_MAX, p->st = OFF;
        break;
    }
}
// One operator: phase (20 bits), modulation (10 bit steps), gain.
INL s32 osc(u32 ph, s32 mod, s32 g) { return sint[((ph >> 10) + mod) & 1023] * g >> 15; }
#define ATTN(p)                                                                                                        \
    ({                                                                                                                 \
        s32 a_ = (p)->lv + (p)->tl;                                                                                    \
        (s32) gain[a_ > EG_MAX ? EG_MAX : a_];                                                                         \
    })
// How many steps of the envelope clock, from step c on, pass before this operator's envelope does anything.
INL u32 eg_rest(const Op *p, u32 c) {
    int s = p->st;
    if (s == OFF || p->rate[s] < 2 || s == SUS && p->lv >= EG_MAX) return 0xffff;
    return -c & ((1u << p->sh[s]) - 1);
}
// `n` samples of a channel added to `out`. The envelopes' clock steps every third sample, but mostly nothing changes
// then: the loops run from one change to the next.
static void ch_render(Ch *c, s32 *out, int n, int t, u32 clock) {
    if (c->dirty) ch_update(c);
    Op *a = &c->op[0], *b = &c->op[1], *d = &c->op[2], *e = &c->op[3];
    static const u8 carr[8] = {8, 8, 8, 8, 10, 14, 14, 15};
    int live = 0;
    for (int o = 0; o < 4; o++)
        if (carr[c->alg] >> o & 1 && (c->op[o].st > REL || c->op[o].lv < 960)) live = 1;
    if (!live) {
        for (int o = 0; o < 4; o++) {
            Op *p = &c->op[o];
            if (p->st != OFF) {
                if (p->st == REL && p->lv >= 960) p->lv = EG_MAX, p->st = OFF;
            }
            p->ph += p->inc * (u32)n;
        }
        c->o0 = c->o1 = c->mem = 0;
        if (c->op[0].st == OFF && c->op[1].st == OFF && c->op[2].st == OFF && c->op[3].st == OFF) return;
    }
    u32 p0 = a->ph, p1 = b->ph, p2 = d->ph, p3 = e->ph, i0 = a->inc, i1 = b->inc, i2 = d->inc, i3 = e->inc;
    s32 o0 = c->o0, o1 = c->o1, mem = c->mem;
    int fb = c->fb ? 10 - c->fb : 0, fbm = c->fb ? -1 : 0;
    u32 keep = egc;
    egc = clock;
    for (int left = n; left > 0;) {
        u32 r = eg_rest(a, egc + 1), q;
        if ((q = eg_rest(b, egc + 1)) < r) r = q;
        if ((q = eg_rest(d, egc + 1)) < r) r = q;
        if ((q = eg_rest(e, egc + 1)) < r) r = q;
        int k = 3 - t + 3 * (int)r, go = k <= left;
        if (!go) k = left;
        left -= k;
        if (live) {
            s32 x0 = ATTN(a), x1 = ATTN(b), x2 = ATTN(d), x3 = ATTN(e), s, s2, s3;
            const s32 *end = out + k;
#define LOOP(body)                                                                                                     \
    do {                                                                                                               \
        s32 f = (o0 + o1) >> fb & fbm;                                                                                 \
        o0 = o1;                                                                                                       \
        o1 = osc(p0, f, x0);                                                                                           \
        body p0 += i0;                                                                                                 \
        p1 += i1;                                                                                                      \
        p2 += i2;                                                                                                      \
        p3 += i3;                                                                                                      \
        *out++ += s;                                                                                                   \
    } while (out != end)
#define M (o0 >> 1)
#define SUM(x)                                                                                                         \
    s = x;                                                                                                             \
    if (s > 8191) s = 8191;                                                                                            \
    if (s < -8192) s = -8192; // (one operator alone never gets there)
            switch (c->alg) {
            case 0: LOOP(s3 = osc(p2, mem >> 1, x2); mem = osc(p1, M, x1); s = osc(p3, s3 >> 1, x3);); break;
            case 1: LOOP(s3 = osc(p2, mem >> 1, x2); mem = osc(p1, 0, x1) + o0; s = osc(p3, s3 >> 1, x3);); break;
            case 2: LOOP(s3 = osc(p2, mem >> 1, x2); mem = osc(p1, 0, x1); s = osc(p3, (s3 + o0) >> 1, x3);); break;
            case 3: LOOP(s3 = osc(p2, 0, x2); s = osc(p3, (s3 + mem) >> 1, x3); mem = osc(p1, M, x1);); break;
            case 4: LOOP(s3 = osc(p2, 0, x2); SUM(osc(p1, M, x1) + osc(p3, s3 >> 1, x3))); break;
            case 5: LOOP(s3 = osc(p2, mem >> 1, x2); mem = o0; SUM(osc(p1, M, x1) + s3 + osc(p3, M, x3))); break;
            case 6: LOOP(SUM(osc(p1, M, x1) + osc(p2, 0, x2) + osc(p3, 0, x3))); break;
            default: LOOP(SUM(o0 + osc(p1, 0, x1) + osc(p2, 0, x2) + osc(p3, 0, x3))); break;
            }
        }
        if (go) {
            egc += 1 + r;
            t = 0;
            eg(a);
            eg(b);
            eg(d);
            eg(e);
        }
    }
    egc = keep;
    if (!live) return;
    a->ph = p0;
    b->ph = p1;
    d->ph = p2;
    e->ph = p3;
    c->o0 = o0;
    c->o1 = o1;
    c->mem = mem;
}

// ================================================================ PSG
static struct {
    u16 n[4];
    u8 vol[4];
    u32 ph[4], lfsr;
    u8 latch, bit;
} psg = {{0}, {15, 15, 15, 15}, {0}, 0x8000};
static s16 pvol[16];
static void psg_w(u32 v) {
    if (v & 0x80) {
        psg.latch = v >> 4 & 7;
        int c = psg.latch >> 1;
        if (psg.latch & 1)
            psg.vol[c] = v & 15;
        else if (c == 3) {
            psg.n[3] = v & 7;
            psg.lfsr = 0x8000;
        } else
            psg.n[c] = (psg.n[c] & 0x3f0) | (v & 15);
    } else {
        int c = psg.latch >> 1;
        if (psg.latch & 1)
            psg.vol[c] = v & 15;
        else if (c == 3) {
            psg.n[3] = v & 7;
            psg.lfsr = 0x8000;
        } else
            psg.n[c] = (psg.n[c] & 15) | (v & 0x3f) << 4;
    }
}
static void psg_render(s32 *out, int n) {
    // Counters run at 3579545 / 16 Hz: 4.2 steps to a sample, 16.16
    const u32 step = (u32)(3579545.0 / 16 / SND_RATE * 65536);
    for (int c = 0; c < 3; c++) {
        int v = pvol[psg.vol[c]];
        if (!v) continue;
        u32 N = psg.n[c] ? psg.n[c] : 1024, half = N << 16, ph = psg.ph[c];
        if (N < 8) {
            for (int i = 0; i < n; i++) out[i] += v / 2;
            continue;
        }
        for (int i = 0; i < n;) {
            ph += step;
            if (ph >= 2 * half) ph -= 2 * half;
            int up = ph < half;
            u32 e = up ? ph : ph - half;
            if (e >= half) { // (the note went up: its place in the old, longer wave comes back a wave at a time)
                i++;
                continue;
            }
            if (e < step) {
                int f = e * (u32)v / step;
                out[i++] += up ? f : v - f; // the edge's share of the sample
                continue;
            }
            int k = (half - 1 - e) / step + 1; // the samples up to the next edge
            if (k > n - i) k = n - i;
            ph += (k - 1) * step;
            if (up)
                for (int j = i; j < i + k; j++) out[j] += v;
            i += k;
        }
        psg.ph[c] = ph;
    }
    int v = pvol[psg.vol[3]];
    if (v) {
        u32 N = (psg.n[3] & 3) == 3 ? (psg.n[2] ? psg.n[2] : 1024) : 16u << (psg.n[3] & 3), full = (N * 2) << 16,
            ph = psg.ph[3];
        for (int i = 0; i < n; i++) {
            ph += step;
            while (ph >= full) {
                ph -= full;
                u32 f = psg.n[3] & 4 ? (psg.lfsr ^ psg.lfsr >> 3) & 1 : psg.lfsr & 1;
                psg.lfsr = psg.lfsr >> 1 | f << 15;
            }
            out[i] += psg.lfsr & 1 ? v : 0;
        }
        psg.ph[3] = ph;
    }
}

// ================================================================ the drum samples (the Z80's loop, in its own time)
static u8 z80[0x2000];
static struct {
    u32 pos, end;
    u32 t, per;
    u8 acc, vol, nib;
    s32 out;
    int on;
} dac;
// A write to the Z80's memory. Its program is not run: only the drum it is asked for matters.
void sound_z80(u32 a, u32 v) {
    a &= 0x1fff;
    z80[a] = (u8)v;
    if (a == 0xffe && v && !(v & 0x80)) dac.on = 2;
}
u32 sound_z80_r(u32 a) {
    a &= 0x1fff;
    return a == 0xfff ? 0 : z80[a];
}
// A drum begins: its place, length and speed from the Z80's tables.
static void dac_start(void) {
    u32 e = z80[0x105 + (z80[0xffe] - 1) * 2] | z80[0x106 + (z80[0xffe] - 1) * 2] << 8;
    z80[0xffe] = 0x80;
    const u8 *q = &z80[e & 0x1fff];
    u32 n = q[2] | q[3] << 8, h = q[4] | q[5] << 8, bank = 0x100 | q[1];
    dac.pos = (bank << 15 | (h & 0x7fff)) - 0x880000;
    dac.end = dac.pos + n;
    dac.acc = 0x80;
    dac.nib = 0;
    dac.on = 1;
    dac.per =
        (u32)((411 + 26.0 * (q[0] ? q[0] : 256)) / 2 / 3579545.0 * SND_RATE * 65536); // samples of ours to one of its
}
static void dac_render(s32 *out, int n) {
    if (dac.on == 2) dac_start();
    if (!dac.on) {
        for (int i = 0; i < n && dac.out; i++) out[i] += dac.out;
        return;
    }
    for (int i = 0; i < n; i++) {
        if (dac.t < 65536) {
            do {
                if (dac.pos >= dac.end || !z80[0xffe]) {
                    dac.on = 0;
                    if (z80[0xffe] == 0x80) z80[0xffe] = 0;
                    break;
                }
                u32 b = dac.pos < ROM_SIZE ? rom[dac.pos ^ 1] : 0, d = dac.nib ? b & 15 : b >> 4;
                if (dac.nib) dac.pos++;
                dac.nib ^= 1;
                dac.acc += z80[0xf5 + d];
                dac.out = ((s32)z80[0x1000 | (z80[0xffd] & 15) << 8 | dac.acc] - 128) << 6;
                dac.t += dac.per;
            } while (dac.t < 65536);
        }
        if (dac.t >= 65536)
            dac.t -= 65536;
        else
            dac.t = 0;
        out[i] += dac.out;
    }
}

// ================================================================ PWM
static s16 pwmq[4096][2];
static u32 pwm_r, pwm_w, pwm_t;
static u16 pwm_l, pwm_cyc = 1047;
static s32 pwm_o[2];
// The 32X's PWM registers.
void sound_pwm(u32 r, u32 v) {
    if (r == 2)
        pwm_cyc = v & 0xfff;
    else if (r == 4 || r == 6 || r == 8) {
        s16 x = (s16)((s32)(v & 0xfff) - pwm_cyc / 2);
        if (pwm_w - pwm_r >= 4095) return;
        if (r == 4)
            pwm_l = x;
        else {
            pwmq[pwm_w & 4095][0] = r == 8 ? x : (s16)pwm_l;
            pwmq[pwm_w & 4095][1] = x;
            pwm_w++;
        }
    }
}
u32 sound_pwm_status(void) {
    u32 n = pwm_w - pwm_r;
    return n > 1500 ? 0x8000 : n == 0 ? 0x4000 : 0;
} // "full" once more than three fields wait
static void pwm_render(s16 *out, int n) {
    if (pwm_r == pwm_w && !pwm_o[0] && !pwm_o[1]) return;
    u32 step = (u32)(23011361.0 / (pwm_cyc > 1 ? pwm_cyc - 1 : 1046) / SND_RATE * 65536);
    for (int i = 0; i < n; i++) {
        pwm_t += step;
        while (pwm_t >= 65536) {
            pwm_t -= 65536;
            if (pwm_r != pwm_w) {
                pwm_o[0] = pwmq[pwm_r & 4095][0] * 8;
                pwm_o[1] = pwmq[pwm_r & 4095][1] * 8;
                pwm_r++;
            } else
                pwm_o[0] = pwm_o[1] = 0;
        }
        s32 l = out[2 * i] + pwm_o[0], r = out[2 * i + 1] + pwm_o[1];
        out[2 * i] = l > 32767 ? 32767 : l < -32768 ? -32768 : l;
        out[2 * i + 1] = r > 32767 ? 32767 : r < -32768 ? -32768 : r;
    }
}

// ================================================================ all together
struct Snd snd;
#ifdef VR_DEBUG
#include <stdio.h>
#include <stdlib.h>
static void ymlog(int p, u32 r, u32 v) {
    static FILE *f;
    static int on = -1;
    if (on < 0) {
        char *e = getenv("YMLOG");
        on = e != 0;
        if (e) f = fopen(e, "wb");
    }
    if (on) {
        u32 w[2] = {frames, (u32)p << 16 | r << 8 | v};
        fwrite(w, 4, 2, f);
    }
}
#else
#define ymlog(p, r, v)
#endif
void sound_ym(int p, u32 r, u32 v) {
    ymlog(p, r, v);
    ym_reg(p, r, v);
}
void sound_psg(u32 v) { psg_w(v & 255); }
void sound_init(void) {
    fm_init();
    for (int i = 0; i < 15; i++) pvol[i] = (s16)(PSG_MAX * pow(10, -0.1 * i));
    pvol[15] = 0;
}
static int mute;
#ifdef VR_DEBUG
void sound_mute(int m) { mute = m; }
#endif
void sound_render(s16 *out, int n) { // stereo, SND_RATE
    static s32 l[512], m[512], r[512], one[512], hp[2];
    while (n > 0) {
        int k = n > 512 ? 512 : n, sides = 0;
        memset(m, 0, k * 4);
        for (int c = 0; c < 6; c++) {
            int pan = ch[c].pan;
            s32 *to = pan == 0xc0 ? m : pan == 0x80 ? l : pan == 0x40 ? r : one;
            if (to != m && !(sides & pan)) { // (few channels are ever at one side)
                memset(to, 0, k * 4);
                sides |= pan | 1;
            }
            if (c == 5 && snd.dac_on) {
                if (!(mute & 4)) dac_render(to, k);
            } else if (!(mute & 1))
                ch_render(&ch[c], to, k, egt, egc);
        }
        egc += (egt + k) / 3;
        egt = (egt + k) % 3;
        if (!(mute & 2)) psg_render(m, k);
        if (sides & 0xc0) {
            if (!(sides & 0x80)) memset(l, 0, k * 4);
            if (!(sides & 0x40)) memset(r, 0, k * 4);
            for (int i = 0; i < k; i++) {
                s32 a = (l[i] + m[i]) * FM_GAIN,
                    b = (r[i] + m[i]) * FM_GAIN; // (and no standing offset: the chips only push one way)
                hp[0] += (a - hp[0]) >> 9;
                hp[1] += (b - hp[1]) >> 9;
                a = (a - hp[0]) >> 8;
                b = (b - hp[1]) >> 8;
                out[2 * i] = a > 32767 ? 32767 : a < -32768 ? -32768 : a;
                out[2 * i + 1] = b > 32767 ? 32767 : b < -32768 ? -32768 : b;
            }
        } else {
            s32 h0 = hp[0], h1 = hp[1];
            for (int i = 0; i < k; i++) { // the same in both ears
                s32 a = m[i] * FM_GAIN, b = a;
                h0 += (a - h0) >> 9;
                h1 += (b - h1) >> 9;
                a = (a - h0) >> 8;
                b = (b - h1) >> 8;
                out[2 * i] = a > 32767 ? 32767 : a < -32768 ? -32768 : a;
                out[2 * i + 1] = b > 32767 ? 32767 : b < -32768 ? -32768 : b;
            }
            hp[0] = h0, hp[1] = h1;
        }
        pwm_render(out, k);
        out += 2 * k;
        n -= k;
    }
}
