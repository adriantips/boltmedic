// What a real PC gets on top: network cards, Wi-Fi, USB, and somebody to call. main.c only knows these as things that may not be there.
#include "ip.h"
#include "../medic.h"
#include "boot.h"
#include "driver.h"
#include "netpc.h"
#include "line.h"
#include "wifiask.h"
#include "pit.h"

#ifndef CMDLINE
#define CMDLINE ""
#endif
char g_cmdline[] = CMDLINE;
extern u64 g_tsc_per_us, g_base; extern int g_calibrated;
struct extra { char magic[8]; u64 tsc_hz; };            // from boot/uefi.c
static int uefi, usb_on, cards_in;
static const char *const kind[] = { "open", "WPA2", "no key for it" };
static struct wifi_net seen[40]; static int nseen, chosen; static u64 listed;

static const char *name_of(struct face *f) { return f->wifi ? "Wi-Fi" : f->nif->name[0] == 'u' ? "USB network" : "cable"; }
static int faces_in(int up) { int n = 0; for (int i = 0; i < NFACE; i++) n += faces[i].nif && !faces[i].wifi && (!up || faces[i].nif->link_up); return n; }

static void usb(void *a) {
    (void)a; void xhci_init(void), usb_hotplug(void);
    usb_on = 1; xhci_init(); usb_hotplug(); usb_on = 2;
}
static void cards(void *a) {                            // looking for cards takes a while and it's nobody's business how long
    (void)a; driver_probe_all(); sleep_for(0); wifi_go(); cards_in = 1;
    struct pci_dev d; int pci_nth(int, int, int, struct pci_dev *);
    // An old BIOS plays keyboard for us as long as nobody touches USB. So only if there's no other way out
    if (uefi || (!faces_in(0) && !pci_nth(2, 0x80, 0, &d))) task_new_kernel(usb, 0, "usb");
}

void pc_clock(struct bootinfo *bi) {                    // right after boot, before anybody asks what time it is
    if (!(bi->boot_flags & BOOT_UEFI)) return;
    uefi = 1; struct extra *x = P2V((u64)bi->boot_drive);
    if (!memcmp(x->magic, "BOLTMEDX", 8) && x->tsc_hz > 100000000 && !g_calibrated) { g_tsc_per_us = x->tsc_hz / 1000000; g_calibrated = 1; }
    apic_tick(1000);
}
void net_start(void) {
    kheap_init(); pci_quiet(); ip_init();
    u64 s[2] = { rdtsc(), now_us() }; krand_stir(s, sizeof s);
    task_new_kernel(cards, 0, "cards"); line_start();
}

// ---- telling people about it, once
static void news(void) {
    static int was[NFACE], line, hinted, wstate; static const char *wwhy = "", *lwhy = "";
    static u32 ip[NFACE];
    for (int i = 0; i < NFACE; i++) {
        struct face *f = &faces[i]; int now = f->nif ? f->state : 0; if (now == was[i] && ip[i] == f->ip) continue;
        if (now == F_OK) say(K_GREEN, "On the network through %s, as %u.%u.%u.%u", name_of(f), f->ip >> 24, f->ip >> 16 & 255, f->ip >> 8 & 255, f->ip & 255);
        else if (was[i] == F_OK) say(K_AMBER, "The network's gone.");
        was[i] = now; ip[i] = f->ip;
    }
    struct wifi_now w;
    if (wifi_state(&w)) {
        if (w.state != wstate && w.state == W_JOINING) say(K_GREEN, "Joining %s...", w.name);
        if (*w.why && strcmp(w.why, wwhy)) {
            static const char *const t[][2] = { { "password", "That password is wrong." }, { "silent", "That network doesn't answer. Too far away?" }, { "refused", "That network doesn't want us." },
                { "gone", "That network isn't here." }, { "stuck", "The Wi-Fi card got stuck, starting it over." }, { "lost", "Lost the Wi-Fi, looking for it." }, { "wpa3", "That network only does WPA3, and BoltMedic doesn't yet." },
                { "work", "That network wants a user name as well, and BoltMedic can't do that." }, { "old", "That network's lock is too old to be safe." }, { "open", "That network has no password, so leave it empty." } };
            for (u32 i = 0; i < ARRLEN(t); i++) if (!strcmp(t[i][0], w.why)) say(K_AMBER, "%s", t[i][1]);
        }
        wwhy = w.why; wstate = w.state;
        if (!hinted && w.scans > 0 && w.state == W_NONE && !faces_in(1) && line_state == L_NONET && ms() > 12000) { hinted = 1; say(K_GREEN, "No cable. Type wifi to pick a network, and the surgeon can help."); }
    }
    if (!hinted && ms() > 40000) { hinted = 1; if (!faces_in(0) && !wifi_state(&w)) say(K_GREY, "No network card found. BoltMedic heals with the fixes it already knows."); }
    if (line_state != line || (line_state == L_AGAIN && strcmp(lwhy, line_why))) {
        if (line_state == L_AGAIN && *line_why && strcmp(lwhy, line_why)) { say(K_AMBER, "Can't reach the surgeon: %s", line_why); lwhy = line_why; }
        if (line_state == L_CLOSED) say(K_AMBER, "%s", line_why);
        if (line_state == L_UP) lwhy = "";
        line = line_state;
    }
}
int net_hope(void) { return line_state == L_CALLING || line_state == L_UP || line_state == L_REST; }    // worth waiting for a moment
const char *net_note(void) {
    struct wifi_now w; int air = wifi_state(&w);
    switch (line_state) {
    case L_CALLING: return "calling the surgeon";
    case L_UP:      return "surgeon away";
    case L_AGAIN:   return "can't reach the surgeon";
    case L_CLOSED:  return "the ward is closed";
    case L_REST:    return "surgeon on call";
    }
    for (int i = 0; i < NFACE; i++) if (faces[i].nif && faces[i].state) return "getting an address";
    if (air && w.state == W_JOINING) return "joining Wi-Fi";
    return "no network";
}
void net_step(void) {
    ip_step(); tasks_step(); ps2_ask();
    static u64 at; if (ms() - at < 200) return;
    at = ms(); news();
    u64 per = clock_hz() / 1000000, d = per > g_tsc_per_us ? per - g_tsc_per_us : g_tsc_per_us - per;
    if (per && d > per / 10) { g_base = rdtsc() - now_us() * per; g_tsc_per_us = per; }     // emulators fool the first measurement
    for (int i = 0; i < MAX_CASES; i++) if (cases[i].state == C_WAITING) line_wake();
}

// ---- commands
static void bars(char *o, int dbm) { int n = dbm > -55 ? 4 : dbm > -67 ? 3 : dbm > -78 ? 2 : 1; for (int i = 0; i < 4; i++) o[i] = i < n ? '|' : '.'; o[4] = 0; }
static void list(void) {
    struct wifi_now w; if (!wifi_state(&w)) { say(K_GREY, cards_in ? "This PC has no Wi-Fi card I know." : "Still looking for cards, ask again in a second."); return; }
    if (w.state == W_OFF) { say(K_GREY, "Wi-Fi is off. Turn it on: wifi on"); return; }
    nseen = wifi_seen(seen, ARRLEN(seen)); listed = ms(); wifi_scan();
    if (!nseen) { say(K_GREY, "Listening... ask again in a few seconds."); return; }
    for (int i = 0; i < nseen; i++) {
        char b[5], n[33]; bars(b, seen[i].dbm); for (int k = 0; k < 33; k++) n[k] = seen[i].name[k] && ((u8)seen[i].name[k] < 32 || (u8)seen[i].name[k] > 126) ? '?' : seen[i].name[k];
        n[32] = 0; int here = w.state == W_ON && !strcmp(w.name, seen[i].name);
        say(here ? K_LIME : seen[i].kind == N_NO ? K_DIM : K_GREEN, "  %2d  %s  %-32s  %s", i + 1, b, n, here ? "you're on it" : kind[seen[i].kind]);
    }
    say(K_GREEN, "Join one by its number: wifi 1");
}
static struct wifi_net want;
static void got_key(const char *k) {
    if (wifi_join(want.name, want.len, k)) say(K_ROSE, "Wi-Fi passwords have 8 to 63 characters. Try again: wifi %d", chosen); else say(K_GREEN, "All right, one moment.");
}
static void pick(int i) {
    if (!listed) nseen = wifi_seen(seen, ARRLEN(seen));
    if (i < 1 || i > nseen) { say(K_ROSE, "There's no number %d. Type wifi for the list.", i); return; }
    want = seen[i - 1]; chosen = i;
    if (want.kind == N_NO) say(K_ROSE, "That one has a lock BoltMedic has no key for. It can do open networks and WPA2.");
    else if (want.kind == N_OPEN) got_key(""); else tui_secret("Password", got_key);
}
static void net(void) {
    int any = 0; struct wifi_now w; extern struct pci_dev pci_all[]; extern int pci_n;
    for (int i = 0; i < NFACE; i++) {
        struct face *f = &faces[i]; if (!f->nif) continue;
        any = 1; const u8 *m = f->nif->mac; static const char *const st[] = { "nothing plugged in", "asking for an address", "asking for an address", "" };
        if (f->wifi && !f->nif->link_up) continue;
        if (f->state == F_OK) say(K_LIME, "  %-12s %u.%u.%u.%u, router %u.%u.%u.%u", name_of(f), f->ip >> 24, f->ip >> 16 & 255, f->ip >> 8 & 255, f->ip & 255, f->gw >> 24, f->gw >> 16 & 255, f->gw >> 8 & 255, f->gw & 255);
        else say(K_GREEN, "  %-12s %02x:%02x:%02x:%02x:%02x:%02x, %s", name_of(f), m[0], m[1], m[2], m[3], m[4], m[5], st[f->state]);
    }
    if (wifi_state(&w)) { any = 1; static const char *const s[] = { "off", "not on a network, type wifi", "looking around", "joining", "on" }; say(K_GREEN, "  %-12s %s, %s %s", "Wi-Fi card", w.chip, s[w.state], w.state >= W_JOINING ? w.name : ""); }
    for (int i = 0; i < pci_n; i++) if (pci_all[i].class == 2) { const char *d = driver_for_pci(&pci_all[i]); say(K_DIM, "  %04x:%04x at %02x:%02x.%d  %s", pci_all[i].vendor, pci_all[i].device, pci_all[i].bus, pci_all[i].slot, pci_all[i].func, d ? d : ""); }
    if (!any) say(K_GREY, "  no network card%s", usb_on ? "" : ". Got one on USB? Type usb");
    say(K_GREEN, "  %-12s %s%s%s", "surgeon", brain_linked ? "on the line" : net_note(), *line_why ? ": " : "", line_why);
}
int net_shell(const char *c, char *rest) {              // 1: that was for us
    if (!strcmp(c, "net")) net();
    else if (!strcmp(c, "usb")) { if (usb_on) say(K_GREEN, "USB is already BoltMedic's."); else { say(K_GREEN, "Taking USB over from the BIOS."); task_new_kernel(usb, 0, "usb"); } }
    else if (strcmp(c, "wifi")) return 0;
    else if (*rest && !wifi_state(&(struct wifi_now){ 0 })) list();       // there's no card, and that's what it'll say
    else if (!strcmp(rest, "off")) { wifi_power(0); say(K_GREEN, "Wi-Fi is off."); }
    else if (!strcmp(rest, "on")) { wifi_power(1); say(K_GREEN, "Wi-Fi is on."); }
    else if (!strcmp(rest, "leave")) { wifi_leave(); say(K_GREEN, "Left."); }
    else if (*rest >= '0' && *rest <= '9') pick(atoi(rest));
    else if (*rest) {                                   // a name, for the ones that hide
        memset(&want, 0, sizeof want); want.len = (int)MIN(strlen(rest), 32ul); memcpy(want.name, rest, (u64)want.len); chosen = 0; tui_secret("Password", got_key);
    } else list();
    return 1;
}
