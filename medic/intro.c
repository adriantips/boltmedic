// Rain, then a name in the rain.
#include "medic.h"
#include "io.h"
#include "timeout.h"
#include "string.h"
#include "keyboard.h"
#include "pmm.h"

extern int tui_skip;

static struct { int y, speed, len; } drop[COLS];        // y in 1/16 cells
static uint8_t heat[ROWS][COLS], glyph[ROWS][COLS];
static uint32_t seed = 0xB0175;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % n; }

static const char *const logo[4] = {
    "   ___       ____  __  ___       ___    ",
    "  / _ )___  / / /_/  |/  /__ ___/ (_)___",
    " / _  / _ \\/ / __/ /|_/ / -_) _  / / __/",
    "/____/\\___/_/\\__/_/  /_/\\__/\\_,_/_/\\__/ ",
};
#define LOGO_W 80
#define LOGO_H 8
#define LOGO_Y 17

// 0 outside, 1 inside the logo's block, 2 on a stroke
static int logo_at(int x, int y, uint8_t *g, uint8_t *colour) {
    x -= (COLS - LOGO_W) / 2; y -= LOGO_Y;
    if (x < -1 || y < 0 || x > LOGO_W || y >= LOGO_H) return 0;
    *g = ' '; *colour = K_GOLD;
    if (x < 0 || x == LOGO_W) return 1;
    int r = y / 2, c = x / 2;
    const char *set = "/\\_|()-,", *k = logo[r][c] == ' ' ? 0 : strchr(set, logo[r][c]);
    if (!k) return 1;
    *g = (uint8_t)(G_LOGO + (k - set) * 4 + y % 2 * 2 + x % 2);
    *colour = c >= 19 - r ? K_WHITE : K_GOLD;           // the M leans, so the border does too
    return 2;
}

static int wait(uint64_t until) {
    wire_poll(); clock_poll();
    while (ms() < until) {
        wire_poll(); clock_poll();
        if (kbd_trygetc() >= 0) tui_skip = 1;
        if (tui_skip) return 1;
        hlt();
    }
    return 0;
}

// len ms of rain; the name burns in from `name` ms on (0: no name)
static int pour(int len, int name) {
    memset(heat, 0, sizeof heat);
    for (int x = 0; x < COLS; x++) { drop[x].y = -(int)rnd(ROWS * 16); drop[x].speed = 9 + (int)rnd(16); drop[x].len = 8 + (int)rnd(20); }
    uint64_t t0 = ms();
    for (int f = 0; ; f++) {
        int t = (int)(ms() - t0);
        if (t >= len) return 0;
        int drying = len - t < 600;
        for (int x = 0; x < COLS; x++) {
            int was = drop[x].y >> 4;
            drop[x].y += drop[x].speed;
            int now = drop[x].y >> 4;
            for (int y = was + 1; y <= now; y++)
                if (y >= 0 && y < ROWS) { heat[y][x] = 15; glyph[y][x] = (uint8_t)(G_RAIN + rnd(NRAIN)); }
            if (now - drop[x].len > ROWS && !drying) { drop[x].y = -(int)rnd(160); drop[x].speed = 9 + (int)rnd(16); }
        }
        for (int y = 0; y < ROWS; y++)
            for (int x = 0; x < COLS; x++) {
                uint8_t g, c;
                if (name && t > name && logo_at(x, y, &g, &c) && (int)(hash(&(int[]){ x, y }, 8) % 600) < t - name) {
                    scr_put(x, y, g, ATTR(c, K_BLACK));
                    continue;
                }
                int h = heat[y][x];
                if (h && (f & 1 || drying)) heat[y][x]--;
                if (h && rnd(24) == 0) glyph[y][x] = (uint8_t)(G_RAIN + rnd(NRAIN));
                scr_put(x, y, h ? glyph[y][x] : ' ', ATTR(h > 13 ? K_WHITE : h > 10 ? K_LIME : h > 5 ? K_GREEN : h > 2 ? K_DIM : K_MOSS, K_BLACK));
            }
        scr_show();
        if (wait(t0 + (uint64_t)t + 33)) return 1;
    }
}

void rain(int len) { tui_skip = 0; pour(len, 0); tui_skip = 0; }

void intro(void) {
    if (!pour(2700, 1300)) {
        for (int y = 0; y < ROWS; y++)
            for (int x = 0; x < COLS; x++) {
                uint8_t g = ' ', c = K_GREEN;
                logo_at(x, y, &g, &c);
                scr_put(x, y, g, ATTR(c, K_BLACK));
            }
        const char *t = "programs don't die here";
        int x0 = (COLS - (int)strlen(t)) / 2;
        uint64_t t0 = ms();
        for (int i = 0; t[i]; i++) {
            scr_put(x0 + i, LOGO_Y + LOGO_H + 2, (uint8_t)t[i], ATTR(K_GREEN, K_BLACK));
            scr_show();
            if (wait(t0 + (uint64_t)(i + 1) * 22)) break;
        }
        if (!tui_skip) wait(ms() + 700);
    }
    tui_skip = 0;
}
