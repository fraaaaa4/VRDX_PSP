// The game's own way of writing, for what the port adds: the letters of its OPTIONS screen, a panel like its menus, and
// the colours of the hour.
#pragma once
#include "vr.h"
enum { DAWN, DAY, SUNSET, NIGHT };
extern int opt_time, opt_triggers, opt_smooth; // what the player chose
extern int opt_changed;                        // the front-end keeps them in its file
const char *time_name(int t);
// Letters: \1 to \4 are the cross, square, circle and triangle. Shades 0 (nothing) and base..base + 3 into an 8-bit
// picture.
int text_width(const char *s);
int text_draw(u8 *o, int pitch, int x, int y, const char *s, int base);
// The pause: rows chosen with up and down.
enum { ROW_RESUME, ROW_RESTART, ROW_CONTROL, ROW_TIME, ROW_MOTION, ROW_MENU, ROWS };
extern int pause_row;
void pause_move(int d); // (up or down a row)
#define PANEL_W 252
#define PANEL_H 148
extern u8 panel_pic[256 * PANEL_H];
extern u32 panel_pal[256]; // 256 bytes a line; 8888 with red first
int panel_make(int blink); // true: the picture has changed
// The hour's light on 5551 colours (bit 15 kept): solid things and the sky.
u16 hour_solid(u16 c);
u16 hour_sky(u16 c);
