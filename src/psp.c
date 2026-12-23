// The PSP around the game: pads, pictures through the graphics chip, sound, and the pace.
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspaudio.h>
#include <psppower.h>
#include <pspdebug.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include "hw.h"
#include "md.h"
#include "sound.h"
#include "extra.h"
#include "poly.h"
#include "geo.h"
#include "style.h"
PSP_MODULE_INFO("VirtuaRacing", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-1024);
PSP_MAIN_THREAD_STACK_SIZE_KB(512);
void machine_start(const u8 *, u32);

static char dir[256];
static int info;
static volatile int quitting;
static void path(char *o, const char *f) { snprintf(o, 300, "%s%s", dir, f); }

// ---- a last word when something is wrong
void fatal(const char *t) {
    sceKernelDisableSubIntr(PSP_VBLANK_INT, 1);
    sceGuSync(0, 0);
    pspDebugScreenInit();
    pspDebugScreenPrintf("\n\n  Virtua Racing\n\n  %s\n\n  HOME to quit.\n", t);
    char p[300];
    path(p, "vr_error.txt");
    FILE *f = fopen(p, "w");
    if (f) {
        fprintf(f, "%s\n", t);
        fclose(f);
    }
    for (;;) sceKernelDelayThread(100000);
}
static int exit_cb(int a, int b, void *c) {
    quitting = 1;
    sceKernelExitGame();
    return 0;
}
static int cb_thread(SceSize n, void *a) {
    sceKernelRegisterExitCallback(sceKernelCreateCallback("exit", exit_cb, 0));
    sceKernelSleepThreadCB();
    return 0;
}

// ---- pictures: the layers are put together dot for dot in video memory, then stretched to the whole screen.
// Four screens go round: one is seen, up to two wait for their turn, one is drawn. A picture is due a fixed time after
// its field, so a field that takes long does not show; the blank's interrupt puts it up, nobody waits for it.
#define FB(k) (512 * 272 * 2 * (k))
#define PIC FB(4)
static u32 __attribute__((aligned(64))) list[0x8000];
static struct Pal2 {
    Pals p;
    u8 room[512];
} __attribute__((aligned(64))) pals_;
#define pals pals_.p
#include "font.h"
static int drawing;
static volatile u32 vbl, seen, done, begun, due_at[4];
static u32 t_ge, t_start; // blanks so far; the pictures shown and finished, by number
typedef struct {
    u16 u, v;
    s16 x, y, z;
} Vtx;
typedef struct {
    u16 u, v;
    u32 c;
    s16 x, y, z, pad;
} VtxC;
// The vertical blank's interrupt: shows the next finished picture when it is due.
static void blank_int(int n, void *a) {
    vbl++;
    u32 s = seen;
    while ((s32)(done - s) > 0 && (s32)(vbl - due_at[(s + 1) & 3]) >= 0) s++;
    if (s != seen) {
        seen = s;
        sceDisplaySetFrameBuf((void *)(0x04000000 + FB(s & 3)), 512, PSP_DISPLAY_PIXEL_FORMAT_565,
                              PSP_DISPLAY_SETBUF_IMMEDIATE);
    }
}
static volatile int heavy; // race pictures the chip took too long for
static volatile int was_race;
// The graphics chip has finished a picture.
static void ge_done(int id) {
    u32 d = sceKernelGetSystemTimeLow() - t_start;
    done = begun;
    t_ge += d;
    if (was_race) heavy = d > 13000 ? heavy + 1 : heavy > 0 ? heavy - 1 : 0;
}
// Waits until the chip is done with what the program is about to change.
static void ge_wait(void) {
    if (drawing) {
        sceGuSync(0, 0);
        drawing = 0;
        done = begun;
    }
}
static void next_blank(void) {
    u32 v = vbl;
    while (vbl == v) sceDisplayWaitVblankStart();
}
// The frame on the screen is about to become the one the game draws in: a picture that is still being made from it has
// to be finished first. (A race's has copies of all it needs.)
static u32 flips;
void on_flip(void) {
    if (!was_race) ge_wait();
    flips++;
}
static void ge_init(void) {
    sceKernelDcacheWritebackInvalidateAll(); // (the list is written past the cache from here on)
    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_5650, (void *)FB(1), 512);
    sceGuDispBuffer(480, 272, (void *)FB(0), 512);
    sceGuOffset(2048 - 240, 2048 - 136);
    sceGuViewport(2048, 2048, 480, 272);
    sceGuScissor(0, 0, 480, 272);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_BLEND);
    sceGuShadeModel(GU_FLAT);
    sceGuClearColor(0);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}
static void show_init(void) {
    sceGuSetCallback(GU_CALLBACK_FINISH, ge_done);
    sceKernelRegisterSubIntrHandler(PSP_VBLANK_INT, 1, blank_int, 0);
    sceKernelEnableSubIntr(PSP_VBLANK_INT, 1);
}
static void strips(int u0, int v0, int w, int h, int x0, int y0, int W,
                   int H) { // in columns, so that the texture cache holds
    int n = (w + 31) / 32;
    Vtx *v = sceGuGetMemory(n * 2 * sizeof(Vtx));
    for (int i = 0; i < n; i++) {
        int a = i * 32, b = a + 32 > w ? w : a + 32;
        Vtx *q = &v[i * 2];
        q[0].u = u0 + a;
        q[0].v = v0;
        q[0].x = x0 + a * W / w;
        q[0].y = y0;
        q[0].z = 0;
        q[1].u = u0 + b;
        q[1].v = v0 + h;
        q[1].x = x0 + b * W / w;
        q[1].y = y0 + H;
        q[1].z = 0;
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, n * 2, 0, v);
}
static void x_layer(const u8 *fb,
                    int mode) { // the 32X's picture by its line table: runs of lines 512 bytes apart go as one piece
    if (mode == 3) {
        sceGuTexImage(0, 512, 256, 512, rle_pic);
        strips(0, 0, 320, 224, 0, 0, 320, 224);
        return;
    }
    int y = 0;
    sceGuTexImage(0, 512, 256, 512, fb);
    while (y < 224) {
        u32 a = (fb[y * 2] << 8 | fb[y * 2 + 1]) * 2 + (vdp32[1] & 1);
        int n = 1;
        while (y + n < 224 && (u32)((fb[(y + n) * 2] << 8 | fb[(y + n) * 2 + 1]) * 2 + (vdp32[1] & 1)) == a + n * 512u)
            n++;
        if ((a & 511) <= 192)
            strips(a & 511, a >> 9, 320, n, 0, y, 320, n);
        else {
            int k = 512 - (a & 511);
            strips(a & 511, a >> 9, k, n, 0, y, k, n);
            strips(0, (a >> 9) + 1, 320 - k, n, k, y, 320 - k, n);
        }
        y += n;
    }
}

// ---- words over the picture
static void box(int x, int y, int w, int h, u32 c) {
    VtxC *v = sceGuGetMemory(2 * sizeof(VtxC));
    memset(v, 0, 2 * sizeof(VtxC));
    v[0].x = x;
    v[0].y = y;
    v[1].x = x + w;
    v[1].y = y + h;
    v[0].c = v[1].c = c;
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
    sceGuEnable(GU_TEXTURE_2D);
}
static int text_w(const char *t) {
    int w = 0;
    for (; *t; t++) w += font_at[(u8)*t - 32].w;
    return w;
}
static int text(int x, int y, u32 c, const char *t) { // (\177 to \202: the cross, square, triangle and circle buttons)
    int n = strlen(t);
    VtxC *v = sceGuGetMemory(n * 2 * sizeof(VtxC)), *q = v;
    for (; *t; t++, q += 2) {
        int k = (u8)*t - 32, w = font_at[k].w;
        q[0].u = font_at[k].x;
        q[0].v = font_at[k].y;
        q[1].u = q[0].u + w;
        q[1].v = q[0].v + FONT_H;
        q[0].c = q[1].c = c;
        q[0].x = x;
        q[0].y = y;
        x += w;
        q[1].x = x;
        q[1].y = y + FONT_H;
        q[0].z = q[1].z = 0;
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, n * 2, 0, v);
    return x;
}
static int soft = 1;
static float last_t = 1; // soft edges; how far between two steps of the game the last picture was
static char stats[96];
// Over the picture: the pause panel and the line of numbers.
static void words(void) {
    static u32 __attribute__((aligned(64))) ink[16];
    if (!ink[15]) {
        for (int i = 0; i < 16; i++) ink[i] = (u32)(i * 17) << 24 | 0xffffff;
        sceKernelDcacheWritebackRange(ink, 64);
    }
    int pause = game_paused();
    if (!pause && !info) return;
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuClutMode(GU_PSM_8888, 0, 255, 0);
    sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    sceGuTexFlush();
    if (pause) { // the game's own kind of panel, at the size of its other pictures
        sceGuClutLoad(32, panel_pal);
        sceGuTexImage(0, 256, 256, 256, panel_pic);
        sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
        sceGuTexFilter(GU_LINEAR, GU_LINEAR);
        box(54, 34, 378 + 6, 210 + 6, 0x60000000);
        strips(0, 0, PANEL_W, PANEL_H, 51, 31, 378, 210);
    }
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexFlush();
    sceGuClutLoad(2, ink);
    sceGuTexImage(0, 256, 128, 256, font_px);
    if (info) {
        box(0, 254, text_w(stats) + 12, 18, 0xb0000000);
        text(6, 254, 0xffffffff, stats);
    }
    sceGuDisable(GU_BLEND);
}

// ---- the races: sky, shapes and words straight at the screen's own size
typedef struct {
    u16 u, v;
    float x, y, z;
} VtxF;
// A textured rectangle in columns of 32 dots, so that the chip's texture cache holds.
static void strips_f(int u0, int v0, int w, int h, float x0, float y0, float sx, float H) {
    int n = (w + 31) / 32;
    VtxF *v = sceGuGetMemory(n * 2 * sizeof(VtxF));
    for (int i = 0; i < n; i++) {
        int a = i * 32, b = a + 32 > w ? w : a + 32;
        VtxF *q = &v[i * 2];
        q[0].u = u0 + a;
        q[0].v = v0;
        q[0].x = x0 + a * sx;
        q[0].y = y0;
        q[0].z = 0;
        q[1].u = u0 + b;
        q[1].v = v0 + h;
        q[1].x = x0 + b * sx;
        q[1].y = y0 + H;
        q[1].z = 0;
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_32BITF | GU_TRANSFORM_2D, n * 2, 0, v);
}
// The words over a race (a quarter of the screen at most) are copied out of the frame buffer, so that the game can go
// on with it while the chip draws; and only the pieces that hold something are drawn.
static u8 __attribute__((aligned(64))) words_pic[256 * 512];
static u16 words_in[256]; // the pieces of 32 dots in each line, as fb_mark
static void words_copy(int b) {
    static u32 had = ~0u;
    if (had == flips) return;
    had = flips;
    for (int l = 1; l < 256; l++) {
        u32 m = fb_mark[b][l], old = words_in[l];
        if (!(m | old)) continue;
        words_in[l] = m;
        const u32a *s = (const u32a *)(fbuf[b] + l * 512);
        u32a *d = (u32a *)(words_pic + l * 512);
        for (u32 k = m | old; k; k >>= 1, m >>= 1, s += 8, d += 8) {
            if (!(k & 1)) continue;
            if (m & 1)
                d[0] = s[0], d[1] = s[1], d[2] = s[2], d[3] = s[3], d[4] = s[4], d[5] = s[5], d[6] = s[6], d[7] = s[7];
            else
                d[0] = d[1] = d[2] = d[3] = d[4] = d[5] = d[6] = d[7] = 0;
        }
    }
}
static void words_piece(int l, int n, float y, float sy) { // n lines from line l of words_pic, to height y
    enum { BAND = 8 };
    VtxF *v = sceGuGetMemory((n / BAND + 1) * 5 * 2 * sizeof(VtxF)), *q = v;
    for (int a = 0; a < n; a += BAND) {
        int h = a + BAND > n ? n - a : BAND;
        u32 m = 0;
        for (int i = l + a - 1; i <= l + a + h; i++)
            m |= i < 256 ? words_in[i] : 0; // (a dot's soft edge reaches into the next line)
        m &= 0x3ff;
        for (int x = 0; m >> x; x++) {
            if (!(m >> x & 1)) continue;
            int e = x;
            while (m >> e & 1) e++;
            float u0 = x ? x * 32 - 1 : 0, u1 = e < 10 ? e * 32 + 1 : 320;
            *q++ = (VtxF){(u16)u0, (u16)(l + a), u0 * 1.5f, y + a * sy, 0};
            *q++ = (VtxF){(u16)u1, (u16)(l + a + h), u1 * 1.5f, y + (a + h) * sy, 0};
            x = e;
        }
    }
    if (q > v) sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_32BITF | GU_TRANSFORM_2D, q - v, 0, v);
}
static void x_words(const u8 *fb, int top, int lines,
                    float sy) { // words_pic by the frame buffer's line table, as x_layer
    sceGuTexImage(0, 512, 256, 512, words_pic);
    int y = top, end = top + lines;
    while (y < end) {
        u32 a = (fb[y * 2] << 8 | fb[y * 2 + 1]) * 2 + (vdp32[1] & 1);
        int n = 1;
        while (y + n < end && (u32)((fb[(y + n) * 2] << 8 | fb[(y + n) * 2 + 1]) * 2 + (vdp32[1] & 1)) == a + n * 512u)
            n++;
        if (a & 511)
            strips_f(a & 511, a >> 9, (a & 511) <= 192 ? 320 : 512 - (a & 511), n, 0, (y - top) * sy, 1.5f, n * sy);
        else
            words_piece(a >> 9, n, (y - top) * sy, sy);
        y += n;
    }
}
typedef struct {
    float u, v, x, y, z;
} VtxT;
static void sky(float at, float W, float sy, int top,
                int lines) { // the layer as one picture 1024 dots round, in two halves, sliding
    float u0 = -at, sx = W / 320;
    while (u0 < 0) u0 += 1024;
    while (u0 >= 1024) u0 -= 1024;
    for (int k = 0; k < 3; k++) { // which part of each half is seen
        float a = k * 512 - u0, b = a + 512;
        if (a < 0) a = 0;
        if (b > 320) b = 320;
        if (b <= a) continue;
        sceGuTexImage(0, 512, 256, 512, sky_pic[k & 1]);
        int n = 0;
        VtxT *v = sceGuGetMemory(24 * sizeof(VtxT));
        for (float x = a; x < b && n < 24; n += 2) {
            float e = x + 32 < b ? x + 32 : b;
            VtxT *q = &v[n];
            q[0].u = u0 + x - k * 512;
            q[0].v = top;
            q[0].x = x * sx;
            q[0].y = 0;
            q[0].z = 0;
            q[1].u = u0 + e - k * 512;
            q[1].v = top + lines;
            q[1].x = e * sx;
            q[1].y = lines * sy;
            q[1].z = 0;
            x = e;
        }
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, n, 0, v);
    }
}
#define SMOOTH_W                                                                                                       \
    960 // the picture for soft edges: twice as wide and nearly twice as high, right behind the four screens
#define SMOOTH_H 512
#define SMOOTH_AT FB(4)
static PVtx __attribute__((aligned(64))) shape_v[POLY_VTX];
static u8 shape_n[POLY_MAX];
// How far between the game's last two steps the next picture is: a third further with every field.
static float moment(void) {
    int s = geo_step();
    return !opt_smooth || !geo_joined() || s >= 2 ? 1 : (s + 1) / 3.f;
} // a step of the game lasts three fields
static int lits(int k, int b) { // geo_lit, over what is further than bucket b
    sceGuShadeModel(GU_SMOOTH);
    for (; k < geo_nl && geo_lit[k].b >= b; k++) {
        if (geo_lit[k].mul)
            sceGuBlendFunc(GU_ADD, GU_DST_COLOR, GU_FIX, 0, 0xffffff);
        else
            sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0xffffff, 0xffffff);
        int i = 0;
        do
            sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, geo_lit[k].n, 0,
                           geo_lv + geo_lit[k].v);
        while (++i < geo_lit[k].mul);
    }
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuShadeModel(GU_FLAT);
    return k;
}
// The solid shapes as lists of the chip's own commands: a new one starts where something lies over the shapes so far.
enum { GE_VADDR = 1, GE_PRIM = 4, GE_RET = 11, GE_BASE = 16, GE_VTYPE = 18, GE_BLEND = 33, GE_SHADE = 80 };
static u32 __attribute__((aligned(64))) fan_list[GEO_FAN * 3 + 256];
static u32 *part[GEO_LITS + 2];
static int parts;
static void fans(void) {
    u32 *o = fan_list;
    u8 *line = (u8 *)o;
    const u16 *k = geo_order, *end = k + geo_nf;
    parts = 0;
    for (int l = 0; parts < GEO_LITS + 2; l++) {
        int last = l < geo_nl ? GEO_BUCKET - 1 - geo_lit[l].b : GEO_BUCKET; // (as geo_key: near is more)
        part[parts++] = o;
#define ROOM()                                                                                                         \
    for (; line < (u8 *)(o + 8); line += 64) LINE_NEW(line)
        ROOM();
        *o++ = GE_BASE << 24 | ((u32)geo_v >> 8 & 0xf0000);
        *o++ = GE_VTYPE << 24 | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D;
        *o++ = GE_BLEND << 24;
        *o++ = GE_SHADE << 24 | geo_smooth;
        u32 thin = 0;
        for (; k < end; k++) {
            u32 key = geo_key[*k];
            if ((int)(key & 0xfff) > last) break;
            ROOM();
            if ((key & GEO_THIN) != thin) { // (nearly all are whole: the chip fills those without reading the picture)
                thin = key & GEO_THIN;
                *o++ = GE_BLEND << 24 | thin >> 15;
            }
            o[0] = geo_fan[*k].v;
            o[1] = geo_fan[*k].n;
            o += 2;
        }
        *o++ = GE_BLEND << 24 | 1;
        *o++ = GE_SHADE << 24;
        *o++ = GE_RET << 24;
        if (l >= geo_nl) break;
    }
}
// A race's picture: sky, solid shapes far to near, flat shapes, then the frame buffer's own words on top.
static void shapes(int k, const u8 *fb, int cut, u32 bg) {
    int top = cut ? 16 : 0, lines = cut ? 192 : 224, inv = vdp32[0] >> 7 & 1;
    float W = soft ? SMOOTH_W : 480, H = soft ? SMOOTH_H : 272, t = moment();
    last_t = t;
    GView g = {W / 320, H / lines, W, H, top};
    if (!cut) g.h = 208 * g.sy;
    for (int i = 0; i < 256; i++)
        if (!(pals.high[i] & 0x8000)) pals.high[i] = 0;
    static u32 solid[256]; // the 256 colours as the chip takes them; 0: not drawn
    for (int i = 0; i < 256; i++) {
        u32 c = hour_solid(pal32[i]);
        solid[i] = (c >> 15 ^ inv) & 1 ? (c & 31) * 0x21 >> 2 | ((c >> 5 & 31) * 0x21 >> 2) << 8 |
                                             ((c >> 10 & 31) * 0x21 >> 2) << 16 | 1 << 24
                                       : 0;
    }
    for (int i = 0; i < 64; i++) pals.md[i] = hour_sky(pals.md[i]);
    bg = hour_sky(bg);
    geo_build(t, &g, solid);
    fans();
    words_copy(k);
    int n = poly_build(k, shape_v, shape_n, g.sx, g.sy, top, g.h, inv, t);
    float at = sky_between(t);
    int sk = sky_ready();
    sceKernelDcacheWritebackAll();
    sceGuStart(GU_DIRECT, list);
    if (soft)
        sceGuDrawBufferList(GU_PSM_5650, (void *)SMOOTH_AT, SMOOTH_W);
    else
        sceGuDrawBufferList(GU_PSM_5650, (void *)FB((done + 1) & 3), 512);
    sceGuScissor(0, 0, (int)W, (int)H);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_BLEND);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuClutMode(GU_PSM_5551, 0, 255, 0);
    sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    sceGuAlphaFunc(GU_GREATER, 0, 255);
    sceGuTexFlush();
    box(0, 0, (int)W, (int)H, 0xff000000 | (bg & 31) << 3 | (bg >> 5 & 31) << 11 | (bg >> 10 & 31) << 19);
    if (vdp.reg[1] & 0x40) {
        sceGuEnable(GU_ALPHA_TEST);
        sceGuClutLoad(8, pals.md);
        if (sk)
            sky(at, W, g.sy, top, lines);
        else {
            sceGuTexImage(0, 512, 256, 512, md_pic);
            strips_f(0, top, 320, lines, 0, 0, g.sx, H);
        }
        sceGuDisable(GU_ALPHA_TEST);
    }
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuDisable(GU_TEXTURE_2D);
    if (!cut) sceGuScissor(0, (int)(16 * g.sy), (int)W, (int)(208 * g.sy));
    if (geo_smooth) { // (light that ends without steps in the screen's 16 bits a dot)
        static const ScePspIMatrix4 even = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
        sceGuSetDither(&even);
        sceGuEnable(GU_DITHER);
    }
    for (int i = 0, l = 0; i < parts; i++) { // the solid shapes, far to near, and what lies over them
        sceGuCallList(part[i]);
        if (l < geo_nl) l = lits(l, geo_lit[l].b);
    }
    if (geo_smooth) sceGuDisable(GU_DITHER);
    if (n) { // the flat ones: one fan after the other, the chip goes on from where the last one's corners ended
        sceGuDrawArray(GU_TRIANGLE_FAN, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, shape_n[0], 0, shape_v);
        for (int i = 1; i < n; i++) sceGuSendCommandi(4, GU_TRIANGLE_FAN << 16 | shape_n[i]);
    }
    sceGuEnable(GU_TEXTURE_2D);
    if (soft) { // to the screen: every dot the mean of about four
        sceGuDisable(GU_BLEND);
        sceGuTexFlush();
        sceGuTexSync();
        sceGuDrawBufferList(GU_PSM_5650, (void *)FB((done + 1) & 3), 512);
        sceGuScissor(0, 0, 480, 272);
        sceGuTexMode(GU_PSM_5650, 0, 0, 0);
        for (int h = 0; h < 2; h++) {
            sceGuTexImage(0, 512, 512, SMOOTH_W, (u8 *)0x04000000 + SMOOTH_AT + h * SMOOTH_W);
            strips_f(0, 0, SMOOTH_W / 2, SMOOTH_H, h * 240, 0, .5f, 272);
        }
        sceGuEnable(GU_BLEND);
        sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    }
    sceGuScissor(0, 0, 480, 272);
    sceGuTexFlush();
    sceGuClutLoad(32, pals.high);
    x_words(fb, top, lines, 272.f / lines);
    sceGuDisable(GU_BLEND);
}

static u32 t_md, last_pic;
// Puts the picture of this moment together and gives it to the chip; `at` is the blank it is due.
static void picture(u32 at) {
    const u8 *fb = fbuf[vdp32[5] & 1];
    int mode = regs32[0] & 1 ? vdp32[0] & 3 : 0;
    ge_wait();
    while ((s32)(done + 1 - seen) > 3)
        next_blank(); // (all four taken: cannot be, as pictures are due within two blanks)
    if (mode == 3) rle_draw(fb);
    int fbn = vdp32[5] & 1, race = mode == 1 && poly_count(fbn) >= 0;
    if (!(race && sky_ready()) && md_dirty | md_moved) {
        u32 t = sceKernelGetSystemTimeLow();
        md_draw();
        md_dirty = 0;
        sceKernelDcacheWritebackRange(md_pic, sizeof md_pic);
        t_md += sceKernelGetSystemTimeLow() - t;
    }
    int k = make_pals(&pals), high = k & 1, low = k & 2, cut = mode == 1 && black_bars(fb);
    u32 bg = pals.back, n = (done + 1) & 3;
    due_at[n] = at;
    if (game_paused()) panel_make(frames / 12 & 1);
    if (race) {
        shapes(fbn, fb, cut, bg);
        goto over;
    }
    sceKernelDcacheWritebackAll();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBufferList(GU_PSM_5650, (void *)PIC, 512);
    sceGuScissor(0, 0, 336, 232);
    sceGuClearColor((bg & 31) << 3 | (bg >> 5 & 31) << 11 | (bg >> 10 & 31) << 19);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuScissor(0, 0, 320, 224);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuClutMode(GU_PSM_5551, 0, 255, 0);
    sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    sceGuAlphaFunc(GU_GREATER, 0, 255);
    sceGuTexFlush();
    if (mode & 1 && low) {
        sceGuDisable(GU_ALPHA_TEST);
        sceGuClutLoad(32, pals.all);
        x_layer(fb, mode);
    }
    sceGuEnable(GU_ALPHA_TEST);
    if (vdp.reg[1] & 0x40) {
        sceGuClutLoad(8, pals.md);
        sceGuTexImage(0, 512, 256, 512, md_pic);
        strips(0, 0, 320, 224, 0, 0, 320, 224);
    }
    if (mode & 1 && high) {
        sceGuClutLoad(32, pals.high);
        x_layer(fb, mode);
    }
    sceGuDisable(GU_ALPHA_TEST);
    sceGuTexFlush();
    sceGuTexSync();
    sceGuDrawBufferList(GU_PSM_5650, (void *)FB(n), 512);
    sceGuScissor(0, 0, 480, 272);
    sceGuTexMode(GU_PSM_5650, 0, 0, 0);
    sceGuTexImage(0, 512, 256, 512, (u8 *)0x04000000 + PIC);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    if (cut)
        strips(0, 16, 320, 192, 0, 0, 480, 272);
    else
        strips(0, 0, 320, 224, 0, 0, 480, 272);
over:
    words();
    t_start = sceKernelGetSystemTimeLow();
    begun = done + 1;
    sceGuFinish();
    drawing = 1;
    last_pic = vbl;
    was_race = race;
    if (!race) last_t = 1;
}

// ---- sound: the game's thread makes it, field by field; another one plays it
#define RING 8192
static s16 ring[RING * 2];
static volatile u32 rw, rr;
static s16 __attribute__((aligned(64))) obuf[2][1024 * 2];
// The sound thread: plays what sound_field has made.
static int snd_thread(SceSize n, void *a) {
    int c = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, 1024, PSP_AUDIO_FORMAT_STEREO), k = 0;
    if (c < 0) return 0;
    while (!quitting) {
        s16 *o = obuf[k ^= 1];
        u32 have = rw - rr, m = have < 1024 ? have : 1024;
        static s16 l, r;
        u32 p = rr & (RING - 1), a = RING - p < m ? RING - p : m;
        memcpy(o, ring + 2 * p, a * 4);
        memcpy(o + 2 * a, ring, (m - a) * 4);
        if (m) l = o[2 * m - 2], r = o[2 * m - 1];
        for (u32 i = m; i < 1024; i++) {
            l -= l >> 6;
            r -= r >> 6;
            o[2 * i] = l;
            o[2 * i + 1] = r;
        } // (late: fade out rather than click)
        rr += m;
        sceAudioOutputBlocking(c, PSP_AUDIO_VOLUME_MAX, o);
    }
    return 0;
}
static void sound_field(void) { // one field at the FM chip's rate, brought to 44.1 kHz
    static s16 b[1100 * 2];
    static u32 pos;
    static s16 l0, r0;
    static u32 frac;
    u32 have = rw - rr;
    if (have > 6000) return; // (ahead: the player catches up)
    frac += (u32)(SND_RATE / 59.94 * 65536);
    int n = frac >> 16;
    frac &= 0xffff;
    sound_render(b + 2, n);
    b[0] = l0;
    b[1] = r0;
    l0 = b[2 * n];
    r0 = b[2 * n + 1];
    const u32 step = (u32)((double)SND_RATE / 44100 * 65536) - (have < 2200 ? 200 : 0) +
                     (have > 3800 ? 200 : 0); // (kept half full by a hair of pitch)
    while ((pos >> 16) < (u32)n) {
        u32 i = pos >> 16;
        s32 f = pos >> 1 & 0x7fff;
        u32 p = rw & (RING - 1);
        ring[2 * p] = b[2 * i] + ((b[2 * i + 2] - b[2 * i]) * f >> 15);
        ring[2 * p + 1] = b[2 * i + 1] + ((b[2 * i + 3] - b[2 * i + 1]) * f >> 15);
        rw++;
        pos += step;
    }
    pos -= (u32)n << 16;
}

// ---- pads. X gas, Square brake, R and L the gears; or R gas, L brake, Circle and Square the gears. Triangle (and
// Circle) the view.
static void options(int save) {
    char p[300];
    path(p, "vr_options.txt");
    FILE *f = fopen(p, save ? "w" : "r");
    if (!f) return;
    if (save)
        fprintf(f, "triggers %d\nrate60 %d\nhour %d\n", opt_triggers, opt_smooth, opt_time);
    else {
        int a = 0, b = 1, c = DAY;
        if (fscanf(f, "triggers %d", &a) == 1 && fscanf(f, " rate60 %d", &b) == 1) fscanf(f, " hour %d", &c);
        opt_triggers = a == 1;
        opt_smooth = b != 0;
        opt_time = c >= 0 && c < 4 ? c : DAY;
    }
    fclose(f);
}
static int letgo;                                            // fields the game's Start is still held down for, to go on
static u32 pause_pad(u32 b, u32 hit, const SceCtrlData *c) { // the panel's rows; what the game's pad reads meanwhile
    static int ny, nx;
    if (letgo) {
        letgo--;
        return letgo > 4 ? 0x80 : 0;
    }
    int y = c->Ly < 50 ? -1 : c->Ly > 205 ? 1 : 0, x = c->Lx < 50 ? -1 : c->Lx > 205 ? 1 : 0;
    if (y && !ny) hit |= y < 0 ? PSP_CTRL_UP : PSP_CTRL_DOWN;
    if (x && !nx) hit |= x < 0 ? PSP_CTRL_LEFT : PSP_CTRL_RIGHT;
    ny = y;
    nx = x;
    if (hit & PSP_CTRL_UP) pause_move(-1);
    if (hit & PSP_CTRL_DOWN) pause_move(1);
    int go = hit & PSP_CTRL_CROSS ? 1 : hit & PSP_CTRL_RIGHT ? 1 : hit & PSP_CTRL_LEFT ? -1 : 0;
    if (go) switch (pause_row) {
        case ROW_CONTROL:
            opt_triggers ^= 1;
            opt_changed = 1;
            break;
        case ROW_TIME:
            opt_time = (opt_time + go) & 3;
            opt_changed = 1;
            break;
        case ROW_MOTION: opt_smooth ^= 1; opt_changed = 1;
        }
    if (hit & PSP_CTRL_CROSS) switch (pause_row) {
        case ROW_RESUME: letgo = 8; break;
        case ROW_RESTART: game_leave(RESTART); break;
        case ROW_MENU: game_leave(MENU);
        }
    if (hit & PSP_CTRL_CIRCLE) letgo = 8;
    if (hit & PSP_CTRL_SQUARE) game_leave(RESTART);
    if (hit & PSP_CTRL_TRIANGLE) game_leave(MENU);
    if (hit) scr_dirty = 1;
    return b & PSP_CTRL_START ? 0x80 : 0;
}
// The PSP's buttons as the game's pad, once a field. Bits: 0x80 Start, 0x40 A, 0x20 C, 0x10 B, 8 right, 4 left, 2
// down, 1 up.
void on_pads(void) {
    SceCtrlData c;
    sceCtrlPeekBufferPositive(&c, 1);
    static u32 old;
    static int was;
    u32 b = c.Buttons, hit = b & ~old, p = 0;
    int race = game_racing(), paused = game_paused();
    old = b;
    if (hit & PSP_CTRL_SELECT) {
        info ^= 1;
        scr_dirty = 1;
    }
    if (paused && !was) pause_row = ROW_RESUME, letgo = 0;
    was = paused;
    if (opt_changed) {
        opt_changed = 0;
        options(1);
    }
    if (paused) {
        pad[0] = leave_pad(pause_pad(b, hit, &c));
        pad[1] = 0;
        return;
    }
    if (b & PSP_CTRL_UP || (!race && c.Ly < 50))
        p |= 1; // (in a race these two are the gears: the cross only, never the stick)
    if (b & PSP_CTRL_DOWN || (!race && c.Ly > 205)) p |= 2;
    if (b & PSP_CTRL_LEFT || c.Lx < 70) p |= 4;
    if (b & PSP_CTRL_RIGHT || c.Lx > 185) p |= 8;
    if (b & PSP_CTRL_START) p |= 0x80;
    if (!race) { // menus: X forward (the game's A), Circle back (its B), Triangle the view in the replay
        if (b & PSP_CTRL_CROSS) p |= 0x40;
        if (b & PSP_CTRL_CIRCLE) p |= game_options() || game_replay() ? 0x80 : 0x10;
        if (b & (PSP_CTRL_TRIANGLE | PSP_CTRL_SQUARE) && game_wants_c()) p |= 0x20;
    } else {
        u32 up = PSP_CTRL_RTRIGGER, down = PSP_CTRL_LTRIGGER, gas = PSP_CTRL_CROSS, brake = PSP_CTRL_SQUARE,
            view = PSP_CTRL_TRIANGLE | PSP_CTRL_CIRCLE;
        if (opt_triggers)
            gas = PSP_CTRL_RTRIGGER, brake = PSP_CTRL_LTRIGGER, up = PSP_CTRL_CIRCLE, down = PSP_CTRL_SQUARE,
            view = PSP_CTRL_TRIANGLE;
        if (lamps_can()) {
            u32 lamp = opt_triggers ? PSP_CTRL_CROSS : PSP_CTRL_CIRCLE;
            if (hit & lamp) geo_lamps ^= 1;
            view &= ~lamp;
        }
        if (b & gas) p |= 0x10;
        if (b & brake) p |= 0x40;
        if (b & view) p |= 0x20; // the game's B, A and C
        if (b & up)
            p = (p & ~1) | 2;
        else if (b & down)
            p = (p & ~2) | 1; // (its pad down is the next gear)
    }
    pad[0] = leave_pad(p);
    pad[1] = 0;
}

// ---- time: a vertical blank of the game to each of the screen's; what is late is caught up, within reason
static u32 due, t_work, busy_us;
// The host's part of every field: sound, a new picture if there is one, the numbers, the view's length, and the pace.
void on_vblank(void) {
    static u32 t0, f0, d0, worst;
    static int was;
    md_sync();
    int p = game_paused() ? 1 + (frames / 12 & 1) : 0;
    if (p != was) was = p, scr_dirty = 1; // (and the chosen row blinks)
    s32 late = vbl - due;
    if (late > (s32)worst) worst = late;
    if (heavy > 40) soft = 0;
    int more = last_t < 1 && poly_count(vdp32[5] & 1) >= 0; // (still on the way from one step of the game to the next)
    if (scr_dirty | more && (late <= 1 || vbl - last_pic >= 3)) {
        picture(due + 2);
        scr_dirty = 0;
    } // (late: pictures wait before the game does)
    sound_field(); // (after the picture: the chip is at work meanwhile)
    u32 t = sceKernelGetSystemTimeLow();
    busy_us += t - t_work;
    if (geo_ready()) { // the view is as long as the PSP keeps up with it, field by field with something to spare
        static u32 w[3], cut_at;
        static int calm;
        w[2] = w[1];
        w[1] = w[0];
        w[0] = t - t_work;
        u32 step = w[0] + w[1] + w[2]; // the work of three fields, one step of the game: of 50 ms
        if (late > 0 || step > 45000) {
            calm = 0;
            if (frames - cut_at > 5) { // (the step after next has it)
                cut_at = frames;
                if (geo_far > geo_most) geo_far = geo_most;
                geo_far -= late > 0 ? 0x1000000 : 0x600000;
                if (geo_far < 0x1c00000) {
                    geo_far = 0x1c00000;
                    if (geo_cells > 300) geo_cells -= 100;
                }
            }
        } else if (step > 40000)
            calm = 0;
        else if (++calm >= 30) {
            calm = 0;
            if (geo_cells < 1000)
                geo_cells += 100;
            else if (geo_far < 0x7000000)
                geo_far += 0x400000;
        }
    }
    if (t - t0 > 1000000) {
        u32 d = t - t0;
        snprintf(stats, sizeof stats, "speed %d%%   cpu %d%%   gpu %d%%   vfpu %s   far %d   fps %d   late %d",
                 (int)((frames - f0) * 1668335ull / d), (int)(busy_us * 100ull / d), (int)(t_ge * 100ull / d),
                 geo_vec == 2 ? "on"
                 : geo_vec    ? "-"
                              : "off",
                 geo_far >> 22, (int)((done - d0) * 1000000ull / d), (int)worst);
        t0 = t;
        f0 = frames;
        d0 = done;
        busy_us = t_ge = t_md = worst = 0;
        if (info) scr_dirty = 1;
    }
    due++;
    if ((s32)(vbl - due) > 8) due = vbl;
    while ((s32)(due - vbl) > 0) next_blank();
    t_work = sceKernelGetSystemTimeLow();
}

static int is32x(const char *n) {
    int l = strlen(n);
    return l > 4 && !strcasecmp(n + l - 4, ".32x");
}
int main(int argc, char **argv) {
    if (argc > 0) {
        strncpy(dir, argv[0], 255);
        char *s = strrchr(dir, '/');
        if (s)
            s[1] = 0;
        else
            dir[0] = 0;
    }
    {
        unsigned c;
        __asm__ volatile("cfc1 %0, $31" : "=r"(c));
        c &= ~0x0003ff80u;
        __asm__ volatile("ctc1 %0, $31" : : "r"(c));
    } // (a sum without a result is no reason to stop)
    scePowerSetClockFrequency(333, 333, 166);
    int t = sceKernelCreateThread("callbacks", cb_thread, 0x11, 0xfa0, 0, 0);
    if (t >= 0) sceKernelStartThread(t, 0, 0);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    char name[300] = "";
    SceIoDirent e;
    char dd[256];
    strcpy(dd, dir[0] ? dir : ".");
    {
        int l = strlen(dd);
        if (l > 1 && dd[l - 1] == '/' && dd[l - 2] != ':') dd[l - 1] = 0;
    }
    int d = sceIoDopen(dd);
    memset(&e, 0, sizeof e);
    if (d >= 0) {
        while (sceIoDread(d, &e) > 0) {
            if (is32x(e.d_name) && e.d_name[0] != '.') {
                path(name, e.d_name);
                break;
            }
            memset(&e, 0, sizeof e);
        }
        sceIoDclose(d);
    }
    ge_init();
    if (!name[0]) fatal("Put the Virtua Racing Deluxe ROM (.32x file)\n  in the same folder as EBOOT.PBP.");
    FILE *f = fopen(name, "rb");
    u8 *r = f ? malloc(0x300000) : 0;
    u32 n = r ? fread(r, 1, 0x300000, f) : 0;
    if (f) fclose(f);
    if (n < 0x300000 || memcmp(r + 0x100, "SEGA 32X U", 10))
        fatal("Wrong ROM: Virtua Racing Deluxe (USA), 3 MB, is needed.");
    t = sceKernelCreateThread("sound", snd_thread, 0x12, 0x2000, 0, 0);
    if (t >= 0) sceKernelStartThread(t, 0, 0);
    strcpy(save_dir, dir[0] ? dir : "./");
    poly_ge = 2;
    options(0);
    show_init();
    due = vbl;
    t_work = sceKernelGetSystemTimeLow();
    machine_start(r, n);
    return 0;
}
