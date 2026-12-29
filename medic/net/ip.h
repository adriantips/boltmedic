// Just enough internet for one small machine that wants to call one other machine.
#pragma once
#include "k.h"
#include "netif.h"

enum { F_DOWN, F_ASK, F_WANT, F_OK };           // no cable; looking for an address; about to get one; on the network
struct face {                                   // one way out: a cable, a stick or an antenna
    struct netif *nif;
    int  state, tries, wifi;
    u32  ip, mask, gw, dns[2], server, offer, xid;
    u64  next, dies, since;
    u32  flops; u64 rest;                       // calls that failed through here, and until when we'd rather try another
    struct { u32 ip; u8 mac[6]; u64 at; } arp[16];
};
#define NFACE 8
extern struct face faces[NFACE];
int  face_alive(struct face *f, u32 xid);       // still the same one, still on the network
void ip_init(void), ip_step(void);
int  dns_ask(struct face *f, const char *host, u32 *out, int max);

struct tcp_conn;                                // tls.c calls these by the names BoltOS gave them
#define TCP_AGAIN (-2)
struct tcp_conn *tcp_open(struct face *f, u32 ip, u16 port, u32 timeout_ms);
int  tcp_send(struct tcp_conn *c, const void *b, u32 n);
int  tcp_recv(struct tcp_conn *c, void *b, u32 cap, u32 timeout_ms);     // 0: they hung up, -1: it broke, TCP_AGAIN: nothing yet
void tcp_close(struct tcp_conn *c);
