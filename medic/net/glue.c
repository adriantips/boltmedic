// The odds and ends drivers ask a kernel for.
#include "k.h"
#include "hw.h"
#include "pic.h"
#include "pmm.h"
#include "dma.h"
#include "netif.h"
#include "driver.h"
#include "usb.h"
#include "wl.h"
#include "crypto.h"

int g_wlhold;
void *kzalloc(u64 n) { void *p = kmalloc(n); if (p) memset(p, 0, n); return p; }
void krand_bytes(void *b, u64 n) { crypto_rand_bytes(b, (u32)n); }
void krand_stir(const void *b, u64 n) { crypto_rand_stir(b, (u32)n); }
void net_kick(void) { }                         // the main loop looks at every card a thousand times a second anyway

// ---- PCI. Everybody gets polled and nobody interrupts: one CPU, no locks, no surprises
struct pci_dev pci_all[192]; int pci_n;
#define all pci_all
#define nall pci_n
static u8 seen[32];
static void bus(int b, int deep) {
    if (deep > 8 || seen[b >> 3] >> (b & 7) & 1) return;
    seen[b >> 3] |= (u8)(1 << (b & 7));
    for (int s = 0; s < 32; s++) for (int f = 0; f < 8; f++) {
        u32 id = pci_cfg_read32((u8)b, (u8)s, (u8)f, 0); if ((id & 0xFFFF) == 0xFFFF) { if (!f) break; continue; }
        u32 c = pci_cfg_read32((u8)b, (u8)s, (u8)f, 8), h = pci_cfg_read32((u8)b, (u8)s, (u8)f, 12) >> 16;
        if (nall < (int)ARRLEN(all)) all[nall++] = (struct pci_dev){ .bus = (u8)b, .slot = (u8)s, .func = (u8)f, .vendor = (u16)id, .device = (u16)(id >> 16), .class = (u8)(c >> 24), .subclass = (u8)(c >> 16), .prog_if = (u8)(c >> 8), .revision = (u8)c };
        if ((h & 0x7F) == 1) bus(pci_cfg_read32((u8)b, (u8)s, (u8)f, 24) >> 8 & 255, deep + 1);      // somewhere to go on
        if (!f && !(h & 0x80)) break;
    }
}
static void look(void) { if (nall) return; bus(0, 0); for (int b = 1; b < 256; b++) bus(b, 8); }       // some buses have no bridge you can see
int pci_scan(struct pci_dev *o, int n) { look(); int k = 0; for (; k < nall && k < n; k++) o[k] = all[k]; return k; }
int pci_list(struct pci_dev *o, int n) { return pci_scan(o, n); }
int pci_nth(int cls, int sub, int nth, struct pci_dev *o) { look(); for (int i = 0; i < nall; i++) if (all[i].class == cls && (sub == 0xFF || all[i].subclass == sub) && !nth--) { *o = all[i]; return 1; } return 0; }
int pci_msi_enable(const struct pci_dev *d, uint8_t v) { (void)d; (void)v; return -1; }
int msi_new(irq_handler_t h) { (void)h; return 0; }
void apic_msi_compose(u8 v, u32 *a, u32 *d) { (void)v; *a = *d = 0; }
void pci_quiet(void) {                          // a card whose interrupt nobody answers rings forever
    look();
    for (int i = 0; i < nall; i++) if (all[i].class == 2 || all[i].class == 12) pci_write16(&all[i], 4, pci_read16(&all[i], 4) | 0x400);
    outb(0x21, inb(0x21) | 0xE0); outb(0xA1, inb(0xA1) | 0xEF);         // and the old lines: only clock, keyboard, serial and mouse
}

u64 pmm_alloc_under(u64 n, u64 top) {           // for chips that can't count to 4 GB. The allocator starts at the bottom, so this mostly works out
    u64 a = pmm_alloc_contig(n); if (a && a + n * PAGE_SIZE > top) { pmm_free_contig(a, n); a = 0; } return a;
}

// ---- no disks, except the kind that is a network stick in disguise: a CD with drivers for Windows until somebody ejects it
static const struct usb_id fakes[] = { { 0x0BDA, 0x1A2B, 8, 6, 0x50, 0 }, { 0x0BDA, 0x8151, 8, 6, 0x50, 0 } };
static int eject(const struct usb_iface *f, const struct usb_id *id) {
    (void)id; struct usb_ep e[4]; int n = usb_find_eps(f, f->num, 0, e, 4); struct usb_ep *o = usb_pick_ep(e, n, 2, 0), *i = usb_pick_ep(e, n, 2, 1);
    if (!o || !i) return -1;
    struct usb_ep two[2] = { *o, *i }; two[0].depth = two[1].depth = 1; two[0].bufsz = two[1].bufsz = 512;
    if (usb_open(f->dev, two, 2)) return -1;
    u8 b[31] = { 'U', 'S', 'B', 'C', 1 }, st[64]; b[14] = 6; b[15] = 0x1B; b[19] = 2;
    kprintf("[usb] a network stick that says it's a CD. Ejecting it\n"); usb_claim(f->dev, f->num, "eject");
    if (usb_xfer(two[0].pipe, b, 31, 1000) >= 0) usb_xfer(two[1].pipe, st, 13, 1000);
    return 0;
}
const struct usb_driver usbstor_driver = { "eject", fakes, ARRLEN(fakes), eject };

// ---- and no mouse
void bd_scan(void) { }
int  usbdisk_gone(struct usbdev *d, int pulled) { (void)d; (void)pulled; return 0; }
int  th_mouse_x(void) { return 0; }
int  mouse_y(void) { return 0; }
void th_mouse_inject(int x, int y, u8 b, int w) { (void)x; (void)y; (void)b; (void)w; }
void say_hex(const char *w, const void *p, int n) { (void)w; (void)p; (void)n; }
void virtio_input_poll(void) { }
void usbserial_poll(void) { }
