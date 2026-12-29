// BoltMedic starts here. boltkernel's boot chain calls kmain().
#include "medic.h"
#include "boot.h"
#include "serial.h"
#include "framebuffer.h"
#include "gdt.h"
#include "pic.h"
#include "pit.h"
#include "pmm.h"
#include "vmm.h"
#include "timeout.h"
#include "keyboard.h"
#include "kprintf.h"
#include "string.h"
#include "io.h"

void stackguard_seed(void);

// ---- small things boltkernel asks for and we answer our own way
void kputc(char c) { if (c == '\n') serial_putc('\r'); serial_putc(c); }
void console_reveal(void) { }
int  crash_in_progress(void) { return 0; }
void crash_record(const char *kind, const char *name, struct registers *r) { (void)kind; (void)name; (void)r; }
MAYBE int  apic_active(void) { return 0; }
MAYBE void lapic_eoi(void) { }
void ioapic_mask_irq(uint8_t irq, int masked) { (void)irq; (void)masked; }
void ioapic_route_pci_irq(uint8_t irq, uint8_t vector) { (void)irq; (void)vector; }

void kmain(struct bootinfo *bi) {
    uint64_t t0 = rdtsc();
    stackguard_seed();
    serial_init();
    fb_init(bi);
    gdt_init();
    idt_init();
    pic_init();
    pmm_init(bi);
    vmm_init();
    pit_init(1000);
    timeout_init();
    if (pc_clock) pc_clock(bi);
    keyboard_init();
    pages_init();
    lives_init();
    wire_init();
    font_init();
    scr_init();
    sti();
    cases_init();
    if (net_start) net_start();
    uint64_t mhz = tsc_hz() / 1000000;
    kprintf("medic: up in %lu ms, %lu KB free\n", mhz ? (rdtsc() - t0) / mhz / 1000 : 0, pages_free() * 4);

    intro();
    tui_init();
    say(K_GREEN, "Eight small programs, each with a fatal bug. Try: kill santa");

    while (!clock_good()) { clock_poll(); cpu_pause(); }   // only if the intro was skipped
    uint64_t frame = 0;
    for (;;) {
        wire_poll(); clock_poll();
        if (net_step) net_step();
        for (int c; (c = kbd_trygetc()) >= 0; ) tui_key(c);
        while (kbd_action_get() >= 0) { }
        int busy = cases_step();
        uint64_t t = ms();
        if (t - frame >= 40) { frame = t; tui_frame(); }
        if (!busy) hlt();
    }
}
