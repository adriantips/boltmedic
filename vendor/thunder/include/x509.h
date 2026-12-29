#pragma once
#include <stdint.h>

int tls_verify_chain(const uint8_t *certmsg, uint32_t len, const char *host,
                     uint8_t *spki_out, uint32_t *spki_len, uint32_t spki_cap);

int x509_verify_certverify(const uint8_t *spki, uint32_t spki_len, uint16_t sigalg,
                           const uint8_t *content, uint32_t clen,
                           const uint8_t *sig, uint32_t slen);

extern const char *x509_why;
void x509_today(uint64_t *from, uint64_t *to);        // what day it is, as 20261229120000, and how sure we are
int  x509_add_root(const uint8_t *der, uint32_t len);
int  x509_root_count(void);
