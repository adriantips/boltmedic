// What Atheros burned into the cards before its AR9300 family. Three chips, three ways to write down the same things. And the settings that come with each chip (atholdtab.c).
#pragma once
#include "k.h"
typedef int8_t s8; typedef int64_t s64;
struct oldtab { const u32 *modes, *common, *fast, *cck, *jp, *rx[3], *tx[4], *pcie; };
extern const struct oldtab old_9280, old_9285, old_9287;
#define P_ __attribute__((packed))
struct oldspur { u16 at; u8 lo, hi; } P_;
struct oldbase { u16 len, sum, ver; u8 can, misc; u16 dom[2]; u8 mac[6], rxc, txc; u16 kill, bt, cap; u32 build; u8 type; } P_;
// powers count in half dB. A channel is one byte: 2300 + n, or 4800 + 5n, and 255 is nobody. A target is a channel and then what each speed may do there
struct old80m { u32 ant[3], com; s8 gain[3]; u8 turn, att[3], mar[3], adc, pga, lna[3], xoff, rxon, xon, loud, nf[3], gains, xpd; s8 iqi[3], iqq[3]; u8 over, ob, db, bias, less2, less3, data, paon, more40, att1[3], mar1[3], turn40, att2[3], mar2[3], ob1, db1, flags, misc; u16 bf[3]; u8 x[6]; struct oldspur spur[5]; } P_;
struct old80 { struct oldbase b; u8 clk, fast, div, rxg, hi5, open, lp, txg, rcm, cck; s8 off; u8 frac, x[21], cust[64]; struct old80m m[2]; u8 pf5[8], pf2[4], cal5[3][8][40], cal2[3][4][40], leg5[8][5], h205[8][9], h405[8][9], fcck[3][5], leg2[4][5], h202[4][9], h402[4][9], ci[24], ce[24][3][8][2], pad; } P_;
struct old85m { u32 ant[1], com; s8 gain[1]; u8 turn, att[1], mar[1], adc, pga, lna[1], xoff, rxon, xon, loud, nf[1], gains, xpd; s8 iqi[1], iqq[1]; u8 over, ob01, db01, bias, data, paon, more40, att1[1], mar1[1], turn40, att2[1], mar2[1], dc01, ver, ob23, ob4, db23, db4, dc23, dc4, div, flc, scale, x; struct oldspur spur[5]; } P_;
struct old85 { struct oldbase b; u8 txg, cust[20]; struct old85m m; u8 pf2[3], cal2[1][3][20], fcck[3][5], leg2[3][5], h202[3][9], h402[3][9], ci[12], ce[12][1][4][2], pad; } P_;
struct old87m { u32 ant[2], com; s8 gain[2]; u8 turn, att[2], mar[2], adc, xoff, rxon, xon, loud, nf[2], gains, xpd; s8 iqi[2], iqq[2]; u8 over, bias, data, paon, more40, att1[2], mar1[2], turn40, ver, db1, db2, obc, obp, obq, obo, x[30]; struct oldspur spur[5]; } P_;
struct old87 { struct oldbase b; u8 open; s8 off, slope, slope2; u8 x[29], cust[32]; struct old87m m; u8 pf2[3], cal2[2][3][40], fcck[3][5], leg2[3][5], h202[3][9], h402[3][9], ci[12], ce[12][2][4][2], pad; } P_;
_Static_assert(sizeof(struct old80) == 3256 && sizeof(struct old85) == 376 && sizeof(struct old87) == 727, "a card's own data");
