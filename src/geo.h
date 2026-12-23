// The races' solid shapes, worked out here from the game's own lists of models: once for each picture of the PSP,
// between one step of the game and the next, with fractions of a dot.
#pragma once
#include "vr.h"
#include "poly.h"
#define GEO_FAN 4096
#define GEO_VTX 32768
#define GEO_BUCKET 4096
typedef struct {
    float x, y, z;
} GVtx;
typedef struct {
    u32 v, n;
} GFan; // the graphics chip's two commands for one shape: where its corners are, and a fan of n of them (the low half)
#ifdef PSP
#define FAN_AT(p) ((u32)(p) & 0xffffff | 1 << 24)
#else
#define FAN_AT(p) (u32)((p) - geo_v)
#endif
extern PVtx geo_v[GEO_VTX];
extern GFan geo_fan[GEO_FAN];
extern int geo_nv, geo_nf;
extern u16 geo_key[GEO_FAN], geo_order[GEO_FAN]; // each fan's distance (GEO_THIN: seen through); the fans, far to near
#define GEO_THIN 0x8000
typedef struct {
    float sx, sy, w, h;
    int y0;
} GView;              // dots to screen; the screen's size; the line at its top
int geo_ready(void);  // the picture on the 32X's screen has models of its own
int geo_joined(void); // ...and follows from the one before
int geo_step(void);   // fields since it came up
// t 0..1: from the step before to this one. colours: the 256 as the chip takes them, 0 for those not drawn
void geo_build(float t, const GView *g, const u32 *colours);
void geo_flip(int fb);  // this frame buffer is now the one seen
void geo_wiped(int fb); // this frame buffer starts again
void geo_done(int fb);  // the models gathered since the last time belong to this one
u32 geo_fade(u32 model);
void geo_fades(const u32 *models, int n); // (poly.c)
extern int geo_cells;                     // how finely light on the shapes may be worked out: pieces to a picture
extern int geo_far;                       // how far to draw; 0xff0000, four squares of the course, in the original
float sky_between(float t);               // the sky picture's place

// Triangles with a colour in each corner, to be drawn when the shapes further than bucket b are done. mul: how often
// what is there is multiplied by one plus the colour; 0: the colour is added.
#define GEO_LIT 1536
#define GEO_LITS 4
typedef struct {
    int b, v, n, mul;
} GLit;
extern PVtx geo_lv[GEO_LIT];
extern GLit geo_lit[GEO_LITS];
extern int geo_nl, geo_lamps, geo_smooth; // geo_smooth: some shapes have a colour of its own in each corner
extern int geo_most;                      // the furthest stretch of the course in view
int lamps_can(void);
extern int geo_vec; // 2: the vector unit does the inner loops; 0: it did not pass its trial
