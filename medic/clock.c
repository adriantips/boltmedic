// Time. Emulators lose timer ticks and fool the usual calibration, so the CPU's
// counter gets measured against the one honest clock in a PC: the battery one.
#include "medic.h"
#include "io.h"
#include "timeout.h"
#include "pit.h"

static uint64_t hz, last, whole, part;
static int      sec0 = -1, secs;
static uint64_t tsc0;

static int second(void) {
    outb(0x70, 0x0A);
    if (inb(0x71) & 0x80) return -1;            // it's changing right now
    outb(0x70, 0x00);
    int s = inb(0x71);
    return (s >> 4) * 10 + (s & 15);
}

void clock_poll(void) {
    static int now = -1;
    int s = second();
    if (!hz && pit_ticks() > 9000 && tsc_hz()) { ms(); last = rdtsc(); hz = tsc_hz(); }     // that clock is dead
    if (s < 0 || s == now) return;
    uint64_t t = rdtsc();
    if (now >= 0 && sec0 < 0) { sec0 = s; tsc0 = t; secs = 0; }
    else if (sec0 >= 0) {
        secs += (s - now + 60) % 60;
        if (secs >= 1) { ms(); last = t; hz = (t - tsc0) / (uint64_t)secs; }
        if (secs > 600) { sec0 = s; tsc0 = t; secs = 0; }
    }
    now = s;
}

static uint64_t rate(void) { return hz ? hz : tsc_hz() ? tsc_hz() : 1000000000; }

uint64_t us_since(uint64_t tsc) { return (rdtsc() - tsc) / (rate() / 1000000 + !(rate() / 1000000)); }

uint64_t ms(void) {                             // since boot, and never backwards
    static uint64_t tick;
    uint64_t t = rdtsc(), r = rate(), n = pit_ticks();
    if (!hz) whole += n - tick;                 // the timer will do until the battery clock has ticked twice
    else {
        part += t - last;
        whole += part / (r / 1000); part %= r / 1000;
    }
    last = t; tick = n;
    return whole;
}
int clock_good(void) { return hz != 0; }
uint64_t clock_hz(void) { return hz; }
