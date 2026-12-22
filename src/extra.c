// What the port adds around the game: which scene is on, leaving a race or a replay from the pause, and the records
// file. Nothing here changes the game's code: it reads and writes the game's own state words in work RAM.
#include <stdio.h>
#include "hw.h"
#include "extra.h"
// The game's state words in its work RAM.
#define SCENE m32(ram68, 0x0002) // the handler the main loop calls, field after field
#define STEP m16(ram68, 0xc87e)
#define SUB                                                                                                            \
    m8(ram68,                                                                                                          \
       0xc8c5) // inside STEP 0x10 (the race stands still): 0 and 4 the way in, 8 paused, 0xc and more the way out
int leaving;
static u32 loader = 0x884a3e;
static int held;
static int race(u32 s) { return s == 0x884cbc || s == 0x885024 || s == 0x885308; }
#define REPLAY 0x885618
static int run(u32 s) { return race(s) || s == REPLAY; } // what the game's own pause can stop
int game_replay(void) { return SCENE == REPLAY; }
int game_wants_c(void) { return SCENE == 0x885618 || SCENE == 0x892056; } // the replay (view), the records (page down)
int game_options(void) { return SCENE == 0x893312; }
int game_racing(void) { return race(SCENE); }
int game_paused(void) { return run(SCENE) && STEP == 0x10 && SUB == 8 && !leaving; }
// Leaves the paused race or replay: RESTART or MENU.
void game_leave(int where) {
    if (game_paused()) leaving = where, held = 0;
}
// B, C and A together end a paused race: the 32X game's own combination.
u32 leave_pad(u32 pad) {
    if (!leaving) return pad;
    if (SUB == 8 && STEP == 0x10 && run(SCENE)) return held++ & 7 ? 0x70 : 0;
    return 0;
}
// ---- the records and the level, kept in a file (the cartridge had nothing to keep them in)
char save_dir[256];
static const struct {
    u16 a, n;
} part[3] = {{0xef08, 0xbd0}, {0xfdaa, 0xd8}, {0xfda8, 2}}; // best 24 of each course and car, lap records, level
#define SAVE_N (0xbd0 + 0xd8 + 2)
static u8 kept[SAVE_N];
static int have;
// The records and the level out of work RAM.
static void gather(u8 *o) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < part[i].n; j++) *o++ = m8(ram68, part[i].a + j);
    o[-2] = 0;
} // (the other byte says which way round the course is)
// The checksum at the end of the file.
static u32 sum(const u8 *p) {
    u32 s = 0x56524458;
    for (int i = 0; i < SAVE_N; i++) s = (s << 5 | s >> 27) ^ p[i];
    return s;
}
static FILE *open_save(const char *ext, const char *how) {
    char p[300];
    snprintf(p, sizeof p, "%svr_records.%s", save_dir, ext);
    return fopen(p, how);
}
// Reads a records file and, if it is whole, puts it into work RAM.
static int load(const char *ext) {
    u8 b[SAVE_N];
    u32 c = 0;
    FILE *f = open_save(ext, "rb");
    if (!f) return 0;
    int ok = fread(b, 1, SAVE_N, f) == SAVE_N && fread(&c, 4, 1, f) == 1 && c == sum(b) && b[SAVE_N - 1] < 3;
    fclose(f);
    if (!ok) return 0;
    const u8 *q = b;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < part[i].n; j++, q++)
            if (part[i].a + j != 0xfda8) p8(ram68, part[i].a + j, *q);
    return 1;
}
// Loads the records once the game has set up its own, and saves them a second after they last changed, never in a
// race.
static void records(void) {
    static u32 since;
    static u8 now[SAVE_N], last[SAVE_N];
    if (!save_dir[0]) return;
    if (!have) {
        if (m32(ram68, 0xfdaa) != m32(rom, 0x1b73c) || !m32(ram68, 0xef08)) return;
        have = 1;
        if (!load("sav")) load("bak");
        gather(kept);
        memcpy(last, kept, SAVE_N);
        return;
    }
    if (frames % 30 || game_racing()) return;
    gather(now);
    if (memcmp(now, last, SAVE_N)) {
        memcpy(last, now, SAVE_N);
        since = frames;
        return;
    } // (still changing: a name is being written)
    if (frames - since < 60 || !memcmp(now, kept, SAVE_N)) return;
    char a[300], b[300];
    snprintf(a, sizeof a, "%svr_records.sav", save_dir);
    snprintf(b, sizeof b, "%svr_records.bak", save_dir);
    remove(b);
    rename(a, b);
    FILE *f = fopen(a, "wb");
    if (!f) return;
    u32 c = sum(now);
    fwrite(now, 1, SAVE_N, f);
    fwrite(&c, 4, 1, f);
    fclose(f);
    memcpy(kept, now, SAVE_N);
}
// After the game's part of every vertical blank: records, no two-player race in the menu, and the way out of a race.
void extra_blank(void) {
    records();
    {
        static int was;
        int *w = &was, c = m8(ram68, 0xa019);
        if (SCENE == 0x892a40) {
            if (c == 2) {
                c = *w < 2 ? 3 : 1;
                p8(ram68, 0xa019, c);
            }
            *w = c;
        }
    } // the mode menu, without the race for two
    u32 s = SCENE;
    if (s == 0x884a3e || s == 0x885100 || s == 0x884d98) loader = s; // how this race was set up
    if (leaving && !run(s)) { // the fade is over and the results are next: not today
        p32(ram68, 2, leaving == RESTART ? loader : 0x8926d2);
        if (leaving == MENU) p8(ram68, 0xc80e, m8(ram68, 0xc80e) & ~8); // (that bit makes the next race a replay)
        p16(ram68, 0xc87e, 0);
        p16(ram68, 0xc8c4, 0);
        p16(ram68, 0xa018, 0);
        p16(ram68, 0xa024, 0);
        leaving = STAY;
    }
}
