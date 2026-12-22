// The races' polygons, kept as shapes for the graphics chip instead of being filled line by line in the frame buffer.
#pragma once
#include "vr.h"
typedef struct {
    u32 c;
    float x, y, z;
} PVtx;
extern int poly_ge;     // the front-end draws them (0: the translated code fills them, as the 32X did)
int poly_count(int fb); // how many wait with this frame buffer; -1: its picture is whole as it is
// Vertices for all of them, as fans one after the other; `len` gets each fan's length. x from the left edge, y from
// line y0, scaled by sx and sy, cut to 0..320 sx, 0..h (the graphics chip takes nothing far outside). Returns the
// number of fans. t 0..1: between the picture before and this one.
int poly_build(int fb, PVtx *v, u8 *len, float sx, float sy, int y0, float h, int inv, float t);
void poly_flip(int fb); // this frame buffer is now the one seen
#define POLY_MAX 2048
#define POLY_VTX 12288
