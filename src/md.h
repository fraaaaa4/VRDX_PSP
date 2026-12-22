// The picture's two layers, ready for the graphics chip: the Mega Drive's as 8-bit colour numbers, the 32X's as it
// lies.
#pragma once
#include "vr.h"
#define MD_W 320
extern u8 md_pic[512 * 224]; // 0 = clear, else a colour of the 64; 512 bytes a line
void md_draw(void);          // all 224 lines
extern u8 md_dirty, scr_dirty,
    md_high; // set by the ports: the layer / anything on the screen changed since the last picture
typedef struct {
    u16 md[64] __attribute__((aligned(64))), all[256] __attribute__((aligned(64))),
        high[256] __attribute__((aligned(64)));
    u32 back;
} Pals;
int make_pals(Pals *p); // 5551 tables: the MD's (0 clear), the 32X's whole, the 32X's front colours only; bit 0 some in
                        // front, bit 1 some behind
int black_bars(const u8 *fb); // the races' black bands (16 lines above and below)
extern u8 rle_pic[512 * 224];
void rle_draw(const u8 *fb); // the 32X's run-length pictures (the logos), opened to dots
extern u8 vr_touch[32];
void md_sync(void);
extern u8 md_moved; // the layer has slid (md_pic is out of date as with md_dirty)
extern u8 sky_pic[2][512 * 224];
int sky_ready(void);
int sky_x(void);
