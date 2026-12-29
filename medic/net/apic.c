// A PC that starts the modern way may never have had its old interrupt controller switched on, or its old clock running.
// So the clock tick comes from inside the CPU, and nobody else gets to interrupt at all.
#include "k.h"
#include "net.h"
#include "netpc.h"

static int on, x2; static volatile u32 *la;
static u64 rdmsr(u32 r) { u32 a, d; __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(r)); return (u64)d << 32 | a; }
static void wrmsr(u32 r, u64 v) { __asm__ volatile("wrmsr" :: "c"(r), "a"((u32)v), "d"((u32)(v >> 32))); }
static void lw(u32 r, u32 v) { if (x2) wrmsr(0x800 + (r >> 4), v); else la[r / 4] = v; }
static u32  lr(u32 r) { return x2 ? (u32)rdmsr(0x800 + (r >> 4)) : la[r / 4]; }

int  apic_active(void) { return on; }
void lapic_eoi(void) { if (on) lw(0xB0, 0); }

void apic_tick(u32 hz) {
    outb(0x21, 0xFF); outb(0xA1, 0xFF);
    volatile u32 *io = P2V(0xFEC00000ull);              // whatever the firmware had ringing here stops now
    io[0] = 1; u32 v = io[4], n = v >> 16 & 255;
    if (v != ~0u && n < 240) for (u32 i = 0; i <= n; i++) { io[0] = 16 + i * 2; io[4] = 1u << 16; }
    u64 b = rdmsr(0x1B); x2 = b >> 10 & 1; if (!(b >> 11 & 1)) wrmsr(0x1B, b | 1u << 11); la = P2V(b & 0xFFFFFF000ull);
    lw(0x80, 0); lw(0x350, 1u << 16); lw(0x360, 1u << 16); lw(0x370, 1u << 16); lw(0xF0, 0x17F);
    lw(0x3E0, 3); lw(0x320, 1u << 16); lw(0x380, ~0u);
    u64 t = now_us(); while (now_us() - t < 20000) cpu_pause();
    u32 per = (~0u - lr(0x390)) / 20;                   // in a millisecond
    lw(0x320, 32 | 1u << 17); lw(0x380, (u32)((u64)per * 1000 / hz)); on = 1;
    kprintf("[apic] ticking, %u counts a millisecond\n", per);
}
// The keyboard would like to interrupt too. It gets asked instead
void ps2_ask(void) {
    if (!on) return;
    for (int i = 0; i < 8; i++) {
        u8 s = inb(0x64); if (s == 0xFF || !(s & 1)) return;
        if (s & 0x20) inb(0x60); else __asm__ volatile("int $33");
    }
}
