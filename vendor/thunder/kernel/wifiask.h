// What BoltMedic asks the Wi-Fi part.
#pragma once
enum { W_OFF, W_NONE, W_LOOKING, W_JOINING, W_ON };
enum { N_OPEN, N_WPA2, N_NO };                  // N_NO: a kind of lock we have no key for
struct wifi_now { const char *chip, *why; int state, dbm, ch, busy; char name[33]; unsigned long scans; };
struct wifi_net { char name[33]; int len, dbm, kind; };
int  wifi_state(struct wifi_now *o);            // 0: no card
int  wifi_seen(struct wifi_net *o, int max);
int  wifi_join(const char *name, int len, const char *key);      // -1: that can't be a password
void wifi_go(void), wifi_scan(void), wifi_leave(void), wifi_power(int on);
