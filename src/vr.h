// Virtua Racing Deluxe port: the machine's memory as the game's own code sees it.
// All memories hold the game's big-endian 16-bit words in host order, so a word is one load on a little-endian CPU.
#pragma once
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define INL static inline __attribute__((always_inline))
typedef u16 __attribute__((may_alias)) u16a;
typedef u32 __attribute__((may_alias)) u32a;

#define ROM_SIZE 0x300000
extern u8 *rom;                                          // the cartridge, words in host order
extern u8 ram68[0x10000] __attribute__((aligned(64)));   // 68000 work RAM (0xff0000)
extern u8 sdram[0x40000] __attribute__((aligned(64)));   // SH-2 SDRAM (0x06000000)
extern u8 fbuf[2][0x20000] __attribute__((aligned(64))); // the two 32X frame buffers
extern u8 *fb_w;                                         // the one being drawn (the other is on the screen)

// The PSP's caches hold lines of 64 bytes. LINE_NEW: this line is about to be written whole, so what memory has of it
// need not be read first ("create dirty exclusive"). LINE_ASK: this one is wanted soon.
#ifdef PSP
#define LINE_NEW(p) __asm__ volatile("cache 0x18, 0(%0)" : : "r"(p) : "memory")
#define LINE_ASK(p) __asm__ volatile("cache 0x1e, 0(%0)" : : "r"(p))
#elif defined(SIM)
void line_new(void *p); // (for the cost simulator)
#define LINE_NEW(p) line_new(p)
#define LINE_ASK(p) ((void)(p))
#else
#define LINE_NEW(p) ((void)(p))
#define LINE_ASK(p) ((void)(p))
#endif

INL u32 m8(const u8 *p, u32 a) { return p[a ^ 1]; }
INL u32 m16(const u8 *p, u32 a) { return *(const u16a *)(p + a); }
INL u32 m32(const u8 *p, u32 a) {
    return (u32) * (const u16a *)(p + a) << 16 | *(const u16a *)(p + a + 2);
} // any even address
INL u32 m32a(const u8 *p, u32 a) {
    u32 v = *(const u32a *)(p + a);
    return v << 16 | v >> 16;
} // 4-byte aligned
INL void p8(u8 *p, u32 a, u32 v) { p[a ^ 1] = (u8)v; }
INL void p16(u8 *p, u32 a, u32 v) { *(u16a *)(p + a) = (u16)v; }
INL void p32(u8 *p, u32 a, u32 v) {
    *(u16a *)(p + a) = (u16)(v >> 16);
    *(u16a *)(p + a + 2) = (u16)v;
}
INL void p32a(u8 *p, u32 a, u32 v) { *(u32a *)(p + a) = v << 16 | v >> 16; }

void unported(const char *what, u32 addr) __attribute__((noreturn));
