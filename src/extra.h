// What the port adds to the game's own pause: start the race again, go back to the mode menu.
#pragma once
#include "vr.h"
int game_paused(void); // the race or its replay stands still under the game's "PAUSE"
int game_wants_c(void);
int game_options(void); // the OPTIONS screen, where the way back is its Start
int game_replay(void);  // the replay runs (or is paused)
int game_racing(void);  // a race is on the screen (running or paused)
enum { STAY, RESTART, MENU };
void game_leave(int where); // from the pause: the game's own way out (its fade), then somewhere else than its results
extern int leaving;
u32 leave_pad(u32 pad);    // what the game's pad reads: the way out is held down until the game takes it
void extra_blank(void);    // after the game's part of every vertical blank
extern char save_dir[256]; // where vr_records.sav goes, with its last slash; empty: nowhere
