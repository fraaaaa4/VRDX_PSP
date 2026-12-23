// Everything the port writes or colours in the game's own style: the letters cut out of the ROM's OPTIONS pictures, the
// added lines of the OPTIONS screen, the pause panel, and the colours of the time of day.
#include <stdlib.h>
#include "hw.h"
#include "m68k_rt.h"
#include "gen_own68.h"
#include "style.h"
#include "extra.h"
int opt_time = DAY, opt_triggers, opt_smooth = 1, opt_changed, pause_row;
const char *time_name(int t) {
    static const char *const n[4] = {"DAWN", "DAY", "SUNSET", "NIGHT"};
    return n[t & 3];
}

// ---- letters. The cartridge holds the screen's lines of words as pictures, packed (Kosinski); each letter is cut out
// of one.
static void unpack(u32 a, u8 *o, int room) {
    u8 *const s = o, *const e = o + room;
    int n = 0;
    u32 b = 0;
#define NEXT() m8(rom, a++)
#define REFILL() (b = NEXT(), b |= NEXT() << 8, n = 16)
#define BIT(v)                                                                                                         \
    do {                                                                                                               \
        v = b & 1;                                                                                                     \
        b >>= 1;                                                                                                       \
        if (!--n) REFILL();                                                                                            \
    } while (0)
    REFILL();
    while (o < e) {
        int x, y, z, len;
        u32 back;
        BIT(x);
        if (x) {
            *o++ = NEXT();
            continue;
        }
        BIT(x);
        if (!x) {
            BIT(y);
            BIT(z);
            len = y * 2 + z + 2;
            back = 256 - NEXT();
        } else {
            u32 l = NEXT(), h = NEXT();
            back = 0x2000 - ((h & 0xf8) << 5 | l);
            len = (h & 7) + 2;
            if (!(h & 7)) {
                len = NEXT();
                if (!len) return;
                if (len == 1) continue;
                len++;
            }
        }
        while (len-- && o < e) {
            *o = o - s >= (long)back ? o[-(long)back] : 0;
            o++;
        }
    }
}
static const u8 lean[16] = {4, 4, 4, 4, 3, 3, 3, 2,
                            2, 2, 2, 1, 1, 1, 0, 0}; // how far each line of the letters leans right
typedef struct {
    u8 w, px[16][15];
} Glyph;
static Glyph gl[128];
static int have;
static const struct {
    char c;
    u8 set, line, a, e;
} cutout[] = {// which picture, which line of it, from and to (upright)
              {'A', 0, 1, 86, 94},   {'B', 0, 24, 35, 42}, {'C', 0, 22, 29, 37},  {'D', 0, 1, 12, 20},
              {'E', 0, 1, 21, 28},   {'F', 2, 1, 12, 19},  {'G', 1, 5, 73, 82},   {'H', 1, 6, 12, 20},
              {'I', 0, 1, 103, 107}, {'K', 1, 3, 39, 47},  {'L', 0, 13, 12, 19},  {'M', 0, 1, 30, 39},
              {'N', 0, 1, 50, 59},   {'O', 0, 1, 40, 49},  {'P', 0, 13, 31, 39},  {'R', 0, 1, 77, 85},
              {'S', 0, 1, 60, 68},   {'T', 0, 1, 69, 76},  {'U', 0, 19, 50, 58},  {'V', 1, 0, 78, 86},
              {'W', 1, 12, 43, 52},  {'X', 0, 8, 59, 66},  {'Y', 0, 20, 95, 103}, {'.', 0, 2, 94, 96}};
// Cuts the letters out of the ROM's pictures of words. The colon and the PSP's buttons (\1 to \4) are drawn here.
static void letters(void) {
    static const struct {
        u32 at;
        int w, h;
    } set[3] = {{0xef780, 120, 26 * 16}, {0xf0c00, 104, 13 * 16}, {0xf1570, 136, 10 * 16}};
    if (have) return;
    have = 1;
    for (int k = 0; k < 3; k++) {
        int w = set[k].w, n = w * set[k].h;
        u8 *t = calloc(1, n);
        if (!t) return;
        unpack(set[k].at, t, n);
        for (u32 i = 0; i < sizeof cutout / sizeof *cutout; i++)
            if (cutout[i].set == k) {
                Glyph *g = &gl[(int)cutout[i].c];
                g->w = cutout[i].e - cutout[i].a;
                for (int y = 0; y < 16; y++)
                    for (int x = 0; x < g->w; x++) {
                        int X = cutout[i].a + x - 12 + lean[y];
                        u32 v = X >= 0 && X < w ? t[(cutout[i].line * 16 + y) * w + X] : 0;
                        g->px[y][x] = v ? (v & 3) + 1 : 0;
                    }
            }
        free(t);
    }
    gl[':'].w = 3;
    for (int y = 0; y < 16; y++)
        if (y == 5 || y == 6 || y == 10 || y == 11) gl[':'].px[y][0] = gl[':'].px[y][1] = 1;
    // the PSP's buttons, in the same hand but upright
    static const char *const art[4][12] = {
        {"##.......##", "###.....###", ".###...###.", "..###.###..", "...#####...", "....###....", "...#####...",
         "..###.###..", ".###...###.", "###.....###", "##.......##", "..........."},
        {"###########", "###########", "##.......##", "##.......##", "##.......##", "##.......##", "##.......##",
         "##.......##", "##.......##", "###########", "###########", "..........."},
        {"...#####...", "..#######..", ".##.....##.", "##.......##", "##.......##", "##.......##", "##.......##",
         "##.......##", ".##.....##.", "..#######..", "...#####...", "..........."},
        {".....#.....", "....###....", "....###....", "...##.##...", "...##.##...", "..##...##..", "..##...##..",
         ".##.....##.", ".##.....##.", "###########", "###########", "..........."}};
    for (int k = 0; k < 4; k++) {
        gl[1 + k].w = 12;
        for (int y = 0; y < 12; y++)
            for (int x = 0; x < 11; x++)
                if (art[k][y][x] == '#') gl[1 + k].px[y + 2][x] = 1;
    }
}
#define UP_(c) ((c) >= 1 && (c) <= 4)
int text_width(const char *s) {
    letters();
    int w = 0;
    for (; *s; s++) w += *s == ' ' ? 6 : gl[*s & 127].w + 1;
    return w + 3;
}
// Writes into an 8-bit picture. \1 to \4: the PSP's cross, square, circle and triangle.
int text_draw(u8 *o, int pitch, int x, int y, const char *s, int base) {
    letters();
    for (; *s; s++) {
        if (*s == ' ') {
            x += 6;
            continue;
        }
        const Glyph *g = &gl[*s & 127];
        for (int j = 0; j < 16; j++)
            for (int i = 0; i < g->w; i++)
                if (g->px[j][i]) o[(y + j) * pitch + x + i + (UP_(*s) ? 2 : lean[j])] = base + g->px[j][i] - 1;
        x += g->w + 1;
    }
    return x;
}

// ---- the OPTIONS screen: what was the door to the pad menu says and changes the pedals, and one more line sets the
// hour
#define FB_AT(x, y) (0x4000 + (y) * 512 + (x))
#define Y_CONTROL 136
#define Y_TIME 171
#define Y_EXIT 190
static int on_time;
static u32 scene_was;
static void wipe(int x, int y, int w, int h) {
    memset(fb_mark, 0xff, sizeof fb_mark);
    for (int j = 0; j < h; j++) memset(fb_w + FB_AT(x, y + j), 0, w);
}
static void line(int x, int y, const char *s, int base) { text_draw(fb_w + 0x4000, 512, x, y, s, base); }
static const char *pedals(int t) { return t ? "R GAS  L BRAKE" : "\1 GAS  \2 BRAKE"; }
static const char *gears(int t) { return t ? "\3 UP  \2 DOWN" : "R UP  L DOWN"; }
// Whether the OPTIONS screen is on; forgets the added line when it has just come up.
static int options(void) {
    u32 s = m32(ram68, 2);
    if (s != scene_was) {
        scene_was = s;
        on_time = 0;
    }
    return s == 0x893312;
}
void f_0e35a(void) { // a picture from the SH-2's memory (A0) to the frame buffer (A1), D0 by D1
    if (!options()) {
        gen_0e35a();
        return;
    }
    if (A0 == 0x601ad00) { // the names down the left: EXIT goes lower, by itself
        u32 a0 = A0, a1 = A1, d0 = D0, d1 = D1, a7 = A7;
        D1 = 128;
        gen_0e35a();
        u32 back = PC68;
        A7 -= 4;
        w32(A7, back);
        (void)a7;
        A0 = a0 + 144 * 72;
        A1 = 0x4000000 + FB_AT(56, Y_EXIT);
        D0 = 72;
        D1 = 16;
        gen_0e35a();
        A0 = a0;
        A1 = a1;
        D0 = d0;
        D1 = d1;
        return;
    }
    if (A0 == 0x601da00) { // "Press A, B or C for CONTROL MENU."
        while (r8(0xa15120)) idle68(0x0e360);
        wipe(136, Y_CONTROL, 176, 32);
        line(136, Y_CONTROL, pedals(opt_triggers), 0xcc);
        line(148, Y_CONTROL + 16, "SHIFT:", 0xcc);
        line(151 + text_width("SHIFT:"), Y_CONTROL + 16, gears(opt_triggers), 0xcc);
        int lit = on_time && k16(0xffa026);
        static const char tod[] = "TIME OF DAY:";
        wipe(24, Y_TIME, 270, 16);
        line(127 - text_width(tod), Y_TIME, tod, lit ? 0xe0 : 0xd0);
        line(136, Y_TIME, time_name(opt_time), 0xf0);
        for (int i = 0; i < 4; i++) j16(0xff6e00 + (0xf0 + i) * 2, m16(rom, (lit ? 0x134e0 : 0x134e8) + i * 2));
        RET68();
    }
    gen_0e35a();
}
void f_0e3b4(void) { // the chosen name made darker: a corner (A0), D0 by D1
    if (options() && k8(0xffa019) == 5) {
        if (on_time) RET68();
        A0 += (Y_EXIT - 184) * 512;
    }
    gen_0e3b4();
}
void f_135c4(void) { // the pad, D1: newly pressed start A C B right left down up
    u32 d = D1 & 0xff;
    int c = k8(0xffa019);
    if (d & 0xf0) {
        if (on_time && !(d & 0x80)) {
            D1 &= ~0xffu;
            opt_time = (opt_time + 1) & 3;
            opt_changed = 1;
            j8(0xffc8a4, 0xa9);
        }
    } else if (d & 1) {
        if (on_time)
            on_time = 0, j8(0xffa019, 5);
        else if (c == 5)
            on_time = 1, j8(0xffa019, 0);
    } // up: 5 is EXIT, the hour comes between it and 4
    else if (d & 2) {
        if (on_time)
            on_time = 0, j8(0xffa019, 4);
        else if (c == 4)
            on_time = 1;
    } else if (d & 12 && on_time) {
        D1 &= ~0xffu;
        opt_time = (opt_time + (d & 8 ? 1 : 3)) & 3;
        opt_changed = 1;
        j8(0xffc8a4, 0xa9);
    }
    gen_135c4();
}
void f_137c0(void) { // CONTROL: any button, left or right
    opt_triggers ^= 1;
    opt_changed = 1;
    if ((u16)D2) {
        j8(0xffc8a4, 0xa9);
        j16(0xffc87e, k16(0xffc87e) - 4);
    }
    RET68();
}

// ---- the pause
u8 panel_pic[256 * PANEL_H] __attribute__((aligned(64)));
u32 panel_pal[256] __attribute__((aligned(64)));
static u32 rgb(u32 c) {
    u32 r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    return (r << 3 | r >> 2) | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) << 16 | 0xff000000u;
}
// In the replay nobody drives: no row for the controls.
static int row_there(int i) { return i != ROW_CONTROL || !game_replay(); }
void pause_move(int d) {
    do pause_row = (pause_row + ROWS + d) % ROWS;
    while (!row_there(pause_row));
}
// The pause panel into panel_pic, when something on it has changed. Returns whether it has.
int panel_make(int blink) {
    static int was = -1;
    int all = row_there(ROW_CONTROL),
        now = pause_row | all << 9 | opt_time << 4 | opt_triggers << 6 | opt_smooth << 7 | blink << 8;
    if (now == was) return 0;
    was = now;
    u8 *o = panel_pic;
    u32 r = 0x2545f491;
    static const u32 tile[8] = {0xffb4b0a8, 0xffc4bfb6, 0xffa29e98, 0xffb8b4ae,
                                0xffe0dcd8, 0xffd2cec8, 0xffecE8e4, 0xffdad6d0}; // two kinds of stone, four shades each
    for (int i = 0; i < 8; i++) panel_pal[1 + i] = tile[i];
    panel_pal[9] = 0xfff8f8f8;
    panel_pal[10] = 0xff101010;
    panel_pal[11] = 0xffffffff;
    panel_pal[12] = 0xff00c8ff;
    panel_pal[13] = 0xffd8c8f0;
    for (int i = 0; i < 4; i++) {
        panel_pal[16 + i] = rgb(m16(rom, 0x134e8 + i * 2));
        panel_pal[20 + i] = rgb(m16(rom, 0x134e0 + i * 2));
        static const u16 green[4] = {0x31ca, 0x35eb, 0x3e2d, 0x466f}, dark[4] = {0x14c1, 0x1d22, 0x2984, 0x35e6};
        panel_pal[24 + i] = rgb(green[i]);
        panel_pal[28 + i] = rgb(dark[i]);
    }
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++) {
            r ^= r << 13;
            r ^= r >> 17;
            r ^= r << 5;
            int k = (x / 32 + y / 16) & 1, s = (r & 63) < 5 ? 2 : (r & 63) < 9 ? 3 : (r & 63) < 14;
            o[y * 256 + x] = y % 16 == 0 || x % 32 == 0 ? 13 : 1 + k * 4 + s;
        }
    int y0 = 9, x1 = PANEL_W - 5, y1 = PANEL_H - 5;
    for (int x = 4; x <= x1; x++)
        for (int k = 0; k < 2; k++) o[(y0 + k) * 256 + x] = o[(y1 - k) * 256 + x] = 9 + (x >> 3 & 1);
    for (int y = y0; y <= y1; y++)
        for (int k = 0; k < 2; k++) o[y * 256 + 4 + k] = o[y * 256 + x1 - k] = 9 + (y >> 3 & 1);
    int tw = text_width("PAUSE"), px = (PANEL_W - tw) / 2 - 10;
    for (int y = 1; y < 19; y++)
        for (int x = px; x < px + tw + 20; x++)
            o[y * 256 + x] = y < 3 || y >= 17 || x < px + 2 || x >= px + tw + 18 ? 12 : 11;
    text_draw(o, 256, px + 11, 2, "PAUSE", 20);
    const char *name[ROWS] = {"RESUME", "RESTART", "CONTROL:", "TIME OF DAY:", "MOTION:", "MAIN MENU"},
               *val[ROWS] = {0, 0, pedals(opt_triggers), time_name(opt_time), opt_smooth ? "SMOOTH" : "ORIGINAL", 0};
    for (int i = 0, n = 0; i < ROWS; i++) {
        if (!row_there(i)) continue;
        int lit = i == pause_row && !blink, y = 24 + n++ * (all ? 19 : 23);
        int w = text_width(name[i]);
        text_draw(o, 256, val[i] ? 104 - w : (PANEL_W - w) / 2, y, name[i], lit ? 28 : 24);
        if (val[i]) text_draw(o, 256, 112, y, val[i], lit ? 20 : 16);
    }
    return 1;
}

// ---- the hour. Solid things take the light's colour; the sky goes from its own blue to the hour's, its clouds and
// haze apart.
static u16 mix(float r, float g, float b, u16 c) {
    int R = r + .5f, G = g + .5f, B = b + .5f;
    R = R > 31 ? 31 : R < 0 ? 0 : R;
    G = G > 31 ? 31 : G < 0 ? 0 : G;
    B = B > 31 ? 31 : B < 0 ? 0 : B;
    return R | G << 5 | B << 10 | (c & 0x8000);
}
// The hour's light on what is solid.
u16 hour_solid(u16 c) {
    static const float k[4][3] = {{1.02f, .84f, .80f}, {1, 1, 1}, {1.0f, .70f, .52f}, {.27f, .33f, .56f}};
    if (opt_time == DAY) return c;
    const float *t = k[opt_time & 3];
    return mix((c & 31) * t[0], (c >> 5 & 31) * t[1], (c >> 10 & 31) * t[2], c);
}
// The hour's sky: blue turns into the hour's colours, clouds and haze apart.
u16 hour_sky(u16 c) {
    if (opt_time == DAY) return c;
    float r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31,
          hi = r > g   ? r > b ? r : b
               : g > b ? g
                       : b,
          lo = r < g   ? r < b ? r : b
               : g < b ? g
                       : b;
    if (hi < .5f) return c;
    float w = lo / hi, l = hi / 31;                        // w: from the blue (0) to the white of the clouds (1)
    if ((r > b || g > b) && w < .8f) return hour_solid(c); // grass, hills and rocks under the sky
    static const float deep[4][3] = {{12, 11, 23}, {0}, {9, 4, 17}, {1, 2, 7}},
                       pale[4][3] = {{31, 21, 20}, {0}, {31, 15, 7}, {5, 7, 14}};
    const float *d = deep[opt_time & 3], *p = pale[opt_time & 3];
    float k = w * w * .35f + w * .65f;
    return mix((d[0] + (p[0] - d[0]) * k) * l, (d[1] + (p[1] - d[1]) * k) * l, (d[2] + (p[2] - d[2]) * k) * l, c);
}
