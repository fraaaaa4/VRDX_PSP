// Who runs when: the 68000's code is the main thread; each SH-2 has its own stack and runs while the 68000 waits.
#include <stdio.h>
#include <stdlib.h>
#ifndef __mips__
#include <ucontext.h>
#endif
#include "hw.h"
#include "m68k_rt.h"
#include "sh2_rt.h"
#include "extra.h"
u32 R68[16], PC68, usp, fz;
s32 fn;
u8 fx, fv, fc, imask = 7;
SH2 msh2, ssh2;
void pads_blank(void);
void f_01684(void);
void f_0170a(void);

// The 68000's status register, put together from the flags kept apart in fx fn fz fv fc (see m68k_rt.h).
u32 get_sr(void) { return 0x2000 | imask << 8 | fx << 4 | (fn < 0) << 3 | (fz == 0) << 2 | fv << 1 | fc; }
static int vint_pending;
static void vint(void) { // level 6: the handler runs here, inside the code that waited
    if (imask >= 6) return;
    u32 sr = get_sr();
    vint_pending = 0;
    PUSH32(0xfffffffe);
    A7 -= 2;
    w16(A7, sr);
    imask = 6;
    f_01684();
    if (PC68 != 0xfffffffe) unported("interrupt return", PC68);
}
void set_sr(u32 v) {
    set_ccr(v);
    imask = v >> 8 & 7;
    if (vint_pending) vint();
}
void m68k_reset(void) {}

// The translated function that starts at this ROM offset, or 0.
const struct Fn68 *find68(u32 off) {
    int a = 0, b = fn68_count - 1;
    while (a <= b) {
        int m = (a + b) >> 1;
        if (fn68_table[m].off == off) return &fn68_table[m];
        if (fn68_table[m].off < off)
            a = m + 1;
        else
            b = m - 1;
    }
    return 0;
}
static void main_loop(
    void) { // the loop the game copies to 0xff0000 and patches: call the scene, ask for the blank's work, wait
    for (;;) {
        u32 t = r32(0xff0002);
        PUSH32(0xff0006);
        call68(t);
        if (PC68 != 0xff0006) return;
        w16(0xffc87a, r16(0xff0008));
        set_sr(0x2300);
        while (r16(0xffc87a)) idle68(0xff0010);
    }
}
// Calls 68000 code by its address. An address without a translated function stops the program: see
// docs/DEVELOPING.md.
void call68(u32 a) {
    a &= 0xffffff;
    if (a == 0xff0000) {
        main_loop();
        return;
    }
    if (a == 0xc0) {
        PC68 = r32(A7);
        A7 += 4;
        return;
    } // the 32X's own routine: a write to the cartridge's registers
    u32 off = a >= 0x880000 && a < 0x900000 ? a - 0x880000 : a;
    const struct Fn68 *f = find68(off);
    if (!f) unported("68000 code", a);
    f->fn();
}

// ---- the SH-2s
static int cur;
static void sh_main(int k);
#ifdef __mips__
#define STACK 0x10000
static u8 *stk[2];
static u32 *sp_[3];
void co_switch(u32 **save, u32 *load); // the registers a call keeps, then the other stack
__asm__(".text\n.align 2\n.globl co_switch\n.type co_switch, @function\n.set push\n.set noreorder\nco_switch:\n"
        "addiu $sp,$sp,-48\nsw $16,0($sp)\nsw $17,4($sp)\nsw $18,8($sp)\nsw $19,12($sp)\nsw $20,16($sp)\nsw "
        "$21,20($sp)\nsw $22,24($sp)\nsw $23,28($sp)\nsw $30,32($sp)\nsw $31,36($sp)\n"
        "sw $sp,0($4)\nmove $sp,$5\nlw $16,0($sp)\nlw $17,4($sp)\nlw $18,8($sp)\nlw $19,12($sp)\nlw $20,16($sp)\nlw "
        "$21,20($sp)\nlw $22,24($sp)\nlw $23,28($sp)\nlw $30,32($sp)\nlw $31,36($sp)\n"
        "jr $31\naddiu $sp,$sp,48\n.set pop\n.size co_switch, .-co_switch\n");
// Changes to another stack: 0 the 68000 and the host, 1 the master SH-2, 2 the slave.
static void go(int to) {
    int from = cur;
    cur = to;
    co_switch(&sp_[from], sp_[to]);
}
static void enter0(void) { sh_main(0); }
static void enter1(void) { sh_main(1); }
// Prepares SH-2 k's stack, so that the first go() to it enters sh_main.
static void co_init(int k) {
    u32 *t = (u32 *)(stk[k] + STACK - 128);
    memset(t, 0, 128);
    t[9] = (u32)(k ? enter1 : enter0);
    sp_[k + 1] = t;
}
#else
static ucontext_t cx[3];
static char *stk[2];
// Changes to another stack: 0 the 68000 and the host, 1 the master SH-2, 2 the slave.
static void go(int to) {
    int from = cur;
    cur = to;
    swapcontext(&cx[from], &cx[to]);
}
// Prepares SH-2 k's stack, so that the first go() to it enters sh_main.
static void co_init(int k) {
    getcontext(&cx[k + 1]);
    stk[k] = malloc(1 << 20);
    cx[k + 1].uc_stack.ss_sp = stk[k];
    cx[k + 1].uc_stack.ss_size = 1 << 20;
    cx[k + 1].uc_link = 0;
    makecontext(&cx[k + 1], (void (*)(void))sh_main, 1, k);
}
#endif
// An SH-2's life: from its start address on, never back.
static void sh_main(int k) {
    SH2 *s = k ? &ssh2 : &msh2;
    sh_call(s, 0x06000000 + (k ? 0x288 : 0x280));
    unported("sh2 return to", s->pc);
}
static u32 rounds;
// Called by the translated code wherever an SH-2 waits for something: the next processor gets its turn.
void sh_poll(SH2 *s, u32 pc) {
    s->lastpoll = pc;
    s->polls++;
    if (s->cpu == 0)
        go(2);
    else
        go(0);
}
// Calls SH-2 code by its address. 0xc0000000 is the CPU's data array: which program lies there is found by its first
// bytes.
void sh_call(SH2 *s, u32 a) {
    u32 off;
    if (a >> 28 == 0xc) {
        if (!s->ovl) {
            for (int i = 0; i < sh_novl; i++)
                if (!memcmp(s->da, sdram + sh_ovl[i].off, 32)) s->ovl = sh_ovl[i].off;
            if (!s->ovl) unported("data array program", a);
        }
        off = s->ovl + (a & 0xfff);
    } else
        off = a & 0x3ffff;
    int x = 0, y = sh_count - 1;
    while (x <= y) {
        int m = (x + y) >> 1;
        if (sh_table[m].off == off) {
            sh_table[m].fn(s);
            return;
        }
        if (sh_table[m].off < off)
            x = m + 1;
        else
            y = m - 1;
    }
    unported("sh2 code", a);
}
// Both SH-2s wait for a command and none is on its way.
static int sh_idle(void) {
    return msh2.lastpoll == 0x466 && !(regs32[0x10] >> 8) && ssh2.lastpoll == 0x610 && !(regs32[0x12] >> 8);
}
static void sh_run(void) {
    go(1);
    rounds++;
} // master, then slave, then back here

// ---- time: it passes only when everybody waits
int hint_on;
void on_pads(void);
// A vertical blank: the pads, the game's interrupt, then the port's own work and the picture.
static void blank_begin(void) {
    vdp.vb = 1;
    frames++;
    pads_blank();
    on_pads();
    if (vdp.reg[1] & 0x20) {
        vint_pending = 1;
        vint();
    }
    extra_blank();
    on_vblank();
}
static void blank_end(void) { vdp.vb = 0; }
// Called wherever the 68000 waits. The SH-2s run until they wait too; only then does time pass, half a field at a
// time.
void idle68(u32 pc) {
    static u32 stuck;
    static u32 lastpc;
    if (!sh_idle()) {
        sh_run();
        if (msh2.lastpoll == 0x4254 && ssh2.lastpoll == 0x610) goto pass; // the start's voice plays in its own time
        if (pc != lastpc) stuck = 0, lastpc = pc;
        if (++stuck < 200000) return;
        static int said;
        if (said++ < 20)
            fprintf(stderr, "frame %u ", frames),
                fprintf(stderr, "stuck: 68k at %06x, master %05x, slave %05x, comm %04x %04x %04x %04x\n", pc,
                        msh2.lastpoll, ssh2.lastpoll, regs32[16], regs32[17], regs32[18], regs32[19]);
    }
pass:
    stuck = 0;
    if (vdp.vb)
        blank_end();
    else
        blank_begin();
}
// The STOP instruction: waits for the next vertical blank.
void m68k_stop(u32 sr) {
    set_sr(sr);
    u32 f = frames;
    while (frames == f) idle68(0);
}

void debug_dump(void);
void fatal(const char *text);
// The translated program reached something the port does not have. Says what and where, and ends.
void unported(const char *what, u32 a) {
    debug_dump();
#ifdef __psp__
    static char t[128];
    snprintf(t, sizeof t, "%s %08x, frame %u", what, (unsigned)a, (unsigned)frames);
    fatal(t);
#endif
    fprintf(stderr, "unported %s at %08x (frame %u)\n", what, a, frames);
    exit(3);
}

void sound_init(void);
// Sets the machine up as the console's own start-up code leaves it and runs the game. Never returns.
void machine_start(const u8 *file, u32 size) {
    sound_init();
#ifdef __mips__
    u8 room[2 * STACK + 64];
    stk[0] = (u8 *)(((u32)room + 63) & ~63u);
    stk[1] = stk[0] + STACK; // (inside this thread's own stack)
#endif
    rom = calloc(1, 0x400000);
    for (u32 i = 0; i + 1 < size && i < 0x400000; i += 2) p16(rom, i, file[i] << 8 | file[i + 1]);
    memcpy(sdram, rom + 0x20000, 0xc000);
    for (int k = 0; k < 2; k++) {
        SH2 *s = k ? &ssh2 : &msh2;
        s->cpu = k;
        s->sr = 0xf0;
        s->vbr = k ? 0x06000140 : 0x06000000;
        s->r[15] = 0x06040000;
        co_init(k);
    }
    // where the console's start-up code leaves the machine before the game's own first instruction (0x880a88)
    regs32[0] = 1;
    regs32[0x10] = 0x4d5f;
    regs32[0x11] = regs32[0x13] = 0x4f4b;
    regs32[0x12] = 0x535f;
    sh_run(); // both answer "OK"...
    regs32[0x10] = regs32[0x11] = 0;
    sh_run(); // ...and the master goes to its command loop
    A7 = 0x01000000;
    imask = 7;
    static const u8 r0[] = {4, 0x14, 0x30, 0x3c, 7, 0x6c, 0, 0, 0, 0, 0xff, 0, 0x81, 0x37, 0, 1, 1, 0, 0};
    memcpy(vdp.reg, r0, sizeof r0);
    PC68 = 0x880a88;
    for (;;) call68(PC68);
}
#ifdef VR_DEBUG
static struct {
    u32 pc, want;
    int cpu;
} unw[16];
static int nunw;
void sh_unwind(SH2 *s, u32 want) {
    int i = nunw++ & 15;
    unw[i].pc = s->pc;
    unw[i].want = want;
    unw[i].cpu = s->cpu;
}
void debug_dump(void) {
    for (int i = nunw > 16 ? nunw - 16 : 0; i < nunw; i++)
        fprintf(stderr, "  sh2%d came back to %08x where %08x was due\n", unw[i & 15].cpu, unw[i & 15].pc,
                unw[i & 15].want);
}
#else
void debug_dump(void) {}
#endif
