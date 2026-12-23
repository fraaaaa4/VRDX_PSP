// The machine round the CPUs: 32X registers, frame buffers, the Mega Drive's VDP, the pads and the sound chips' writes.
#pragma once
#include "vr.h"
extern u16 regs32[0x40 / 2]; // 0xa15100 / 0x4000: the 32X system registers (the 8 communication words at 0x20)
extern u16 vdp32[0x10 / 2];  // 0xa15180 / 0x4100: the 32X VDP
extern u16 pal32[256];       // 0xa15200 / 0x4200
extern struct Vdp {
    u16 vram[0x8000], cram[64], vsram[40];
    u8 reg[32];
    u32 addr;
    u8 code, pending, vb, fill, hint;
    int line;
} vdp;
extern u16 pad[2]; // the pads: bits 0-11 up down left right B C A start Z Y X mode, 1 = pressed
extern u32 frames; // vertical blanks so far
u32 vdp_r16(u32 a);
void vdp_w16(u32 a, u32 v);
void fb_word(u32 a, u32 v, int over);
extern u16 fb_mark[2][256];
void fb_byte(u32 a, u32 v);
void dreq_word(u32 v);
void sound_ym(int port, u32 reg, u32 v);
void sound_psg(u32 v);
void sound_z80(u32 a, u32 v);
u32 sound_z80_r(u32 a);
void sound_pwm(u32 r, u32 v);
void video_line_state(void);
void render_frame(u16 *out565, int pitch); // the picture as the machine would show it (test renderer)
void on_vblank(void);                      // the host's part of every vertical blank
extern int trace_hw;
