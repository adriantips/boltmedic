#pragma once
#include <stdint.h>

struct tls_conn;
struct tcp_conn;

struct tls_conn *tls_start(struct tcp_conn *tcp, const char *sni, uint32_t timeout_ms);     // 0: see tls_why, and tcp is still yours
extern const char *tls_why;

int  tls_send(struct tls_conn *c, const void *data, uint32_t len);
int  tls_recv(struct tls_conn *c, void *buf, uint32_t cap, uint32_t timeout_ms);
void tls_close(struct tls_conn *c);
