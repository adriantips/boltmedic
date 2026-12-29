// 128 x 48 cells. Only what changed gets drawn. A ward can read shown[] straight
// out of the machine's memory, so a browser shows exactly what a monitor would.
#include "medic.h"
#include "framebuffer.h"
#include "mm.h"
#include "string.h"
#include <stdarg.h>
#include <stdio.h>

extern const unsigned char font8x8_basic[128][8];

uint8_t  font[256][16];                 // bit 7 is the left pixel
uint32_t palette[16] = {
    0x040806, 0x2C8A54, 0x35C46A, 0x9BFFB0, 0xE8F5EA, 0x86A08D, 0xFFB43A, 0xFF4D4D,
    0x53D7E8, 0x4B7BEC, 0xFF8AD0, 0x0B1810, 0x17402A, 0xFFC93C, 0xE0857A, 0x9ADCF0,
};

static uint16_t cell[ROWS][COLS], shown[ROWS][COLS];
static int all = 1;
int scr_blind;

static uint8_t flip(uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) r |= (uint8_t)((b >> i & 1) << (7 - i));
    return r;
}
static void dot(int g, int x, int y) { if (x >= 0 && x < 8 && y >= 0 && y < 16) font[g][y] |= (uint8_t)(0x80 >> x); }
static void line(int g, int x0, int y0, int x1, int y1) {
    int n = 16;
    for (int i = 0; i <= n; i++) dot(g, (x0 * (n - i) + x1 * i + n / 2) / n, (y0 * (n - i) + y1 * i + n / 2) / n);
}
static void stamp(int g, const uint8_t *rows, int top) { for (int i = 0; i < 8; i++) font[g][top + i] = rows[i]; }

void font_init(void) {
    for (int c = 32; c < 127; c++)
        for (int y = 0; y < 16; y++) font[c][y] = flip(font8x8_basic[c][y / 2]);

    // boxes: which arms each one has (left, right, up, down)
    static const char *const arm[] = { "lr", "ud", "rd", "ld", "ru", "lu", "rud", "lud", "lrd", "lru", "lrud" };
    for (int i = 0; i < 11; i++)
        for (const char *a = arm[i]; *a; a++) {
            int g = G_H + i;
            if (*a == 'l') line(g, 0, 8, 3, 8);
            if (*a == 'r') line(g, 3, 8, 7, 8);
            if (*a == 'u') line(g, 3, 0, 3, 8);
            if (*a == 'd') line(g, 3, 8, 3, 15);
        }
    // the logo's strokes, 16 x 32 each, cut into four cells
    for (int c = 0; c < 8; c++) {
        static uint16_t big[32];
        memset(big, 0, sizeof big);
        for (int y = 0; y < 32; y++) {
            int x = -1, w = 3, d = y < 16 ? 15 - y : y - 16;            // d: how far from the middle
            if (c == 0) x = 14 - y * 15 / 31;
            if (c == 1) x = y * 15 / 31 - 1;
            if (c == 2 && y > 28) { x = 0; w = 16; }
            if (c == 3) x = 7;
            if (c == 4) x = 5 + d * d / 32;
            if (c == 5) x = 9 - d * d / 32;
            if (c == 6 && y > 14 && y < 18) { x = 1; w = 14; }
            if (c == 7 && y > 24) x = 9 - (y - 25) / 2;
            for (int i = 0; i < w && (x >= 0 || c < 2); i++)
                if (x + i >= 0 && x + i < 16) big[y] |= (uint16_t)(0x8000 >> (x + i));
        }
        for (int y = 0; y < 32; y++) {
            font[G_LOGO + c * 4 + y / 16 * 2][y % 16]     = (uint8_t)(big[y] >> 8);
            font[G_LOGO + c * 4 + y / 16 * 2 + 1][y % 16] = (uint8_t)big[y];
        }
    }
    for (int y = 0; y < 16; y++) {
        font[G_FULL][y] = 0xFF;
        font[G_MID][y]   = y & 1 ? 0x55 : 0xAA;
        font[G_LIGHT][y] = y & 1 ? 0x00 : y & 2 ? 0x22 : 0x88;
        font[G_HEAVY][y] = y & 1 ? 0xFF : y & 2 ? 0xDD : 0x77;
        font[G_LOW][y]  = y > 7 ? 0xFF : 0;
        font[G_HIGH][y] = y < 8 ? 0xFF : 0;
    }
    static const uint8_t pics[9][8] = {
        { 0x00, 0x66, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00 },     // heart
        { 0x0E, 0x1C, 0x38, 0x7E, 0x1C, 0x38, 0x60, 0x40 },     // bolt
        { 0x01, 0x03, 0x06, 0x8C, 0xD8, 0x70, 0x20, 0x00 },     // ok
        { 0x00, 0xC6, 0x6C, 0x38, 0x38, 0x6C, 0xC6, 0x00 },     // no
        { 0x00, 0x00, 0x18, 0x3C, 0x3C, 0x18, 0x00, 0x00 },     // dot
        { 0x40, 0x60, 0x70, 0x78, 0x70, 0x60, 0x40, 0x00 },     // arrow
        { 0x3C, 0x7E, 0xDB, 0xDB, 0x7E, 0x3C, 0x3C, 0x24 },     // skull
        { 0x18, 0x18, 0x18, 0xFF, 0xFF, 0x18, 0x18, 0x18 },     // cross
        { 0 },
    };
    for (int i = 0; i < 8; i++) stamp(G_HEART + i, pics[i], 4);

    int e = G_EKG;
    line(e, 0, 10, 7, 10);                                                          // flat
    line(e + 1, 0, 10, 2, 10); line(e + 1, 2, 10, 4, 7); line(e + 1, 4, 7, 6, 10); line(e + 1, 6, 10, 7, 10);
    line(e + 2, 0, 10, 2, 13); line(e + 2, 2, 13, 5, 1); line(e + 2, 5, 1, 7, 1);   // up
    line(e + 3, 0, 1, 3, 15);  line(e + 3, 3, 15, 5, 10); line(e + 3, 5, 10, 7, 10);
    line(e + 4, 0, 10, 2, 8);  line(e + 4, 2, 8, 5, 8);   line(e + 4, 5, 8, 7, 10); // T
    line(e + 5, 0, 10, 1, 4);  line(e + 5, 1, 4, 3, 14);  line(e + 5, 3, 14, 5, 3); line(e + 5, 5, 3, 7, 12);
    line(e + 6, 0, 14, 7, 14);                                                      // dead

    static const uint8_t kana[16][8] = {
        { 0xFE, 0x02, 0x2C, 0x28, 0x20, 0x20, 0x40, 0 }, { 0x06, 0x18, 0x68, 0x08, 0x08, 0x08, 0x08, 0 },
        { 0x10, 0xFE, 0x82, 0x02, 0x04, 0x08, 0x30, 0 }, { 0xFE, 0x10, 0x10, 0x10, 0x10, 0x10, 0xFE, 0 },
        { 0x08, 0xFE, 0x18, 0x28, 0x48, 0x88, 0x18, 0 }, { 0x20, 0xFE, 0x22, 0x22, 0x42, 0x42, 0x8C, 0 },
        { 0x20, 0xFC, 0x20, 0xFE, 0x10, 0x10, 0x10, 0 }, { 0x40, 0x7E, 0x88, 0x08, 0x08, 0x10, 0x20, 0 },
        { 0xFE, 0x02, 0x02, 0x02, 0x02, 0x02, 0xFE, 0 }, { 0x44, 0xFE, 0x44, 0x44, 0x04, 0x08, 0x30, 0 },
        { 0x40, 0x22, 0x82, 0x42, 0x04, 0x08, 0xF0, 0 }, { 0x00, 0x7C, 0x00, 0x00, 0x00, 0xFE, 0x00, 0 },
        { 0x24, 0x24, 0x42, 0x42, 0x42, 0x81, 0x81, 0 }, { 0x80, 0x8E, 0xF0, 0x80, 0x80, 0x80, 0x7E, 0 },
        { 0x70, 0x0E, 0x70, 0x0E, 0x00, 0xF0, 0x0E, 0 }, { 0xFE, 0x02, 0xFE, 0x02, 0x02, 0x02, 0xFE, 0 },
    };
    for (int i = 0; i < 16; i++) {
        for (int y = 0; y < 16; y++) font[G_RAIN + i][y] = kana[i][y / 2];
        for (int y = 0; y < 16; y++) font[G_RAIN + 16 + i][y] = font8x8_basic[(int)"012345789Z:=*+<|"[i]][y / 2];   // mirrored
    }
}

void scr_init(void) {
    for (int y = 0; y < ROWS; y++) for (int x = 0; x < COLS; x++) cell[y][x] = ' ' | ATTR(K_GREEN, K_BLACK) << 8;
    if (fb_present()) fb_fill(palette[K_BLACK]);
}

void scr_put(int x, int y, uint8_t ch, uint8_t attr) {
    if (x >= 0 && x < COLS && y >= 0 && y < ROWS) cell[y][x] = (uint16_t)(ch | attr << 8);
}

int scr_text(int x, int y, uint8_t attr, const char *f, ...) {
    char b[160];
    va_list ap; va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap);
    for (char *s = b; *s; s++) scr_put(x++, y, (uint8_t)*s, attr);
    return x;
}

void scr_fill(int x, int y, int w, int h, uint8_t ch, uint8_t attr) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) scr_put(x + i, y + j, ch, attr);
}

static void draw(int x, int y, uint16_t c) {
    static uint32_t *fb; static uint32_t pitch; static int s, ox, oy;
    if (!fb) {
        if (!fb_present()) return;
        fb = P2V(fb_phys()); pitch = fb_pitch_px();
        s = (int)(fb_width() / (COLS * 8) < fb_height() / (ROWS * 16) ? fb_width() / (COLS * 8) : fb_height() / (ROWS * 16));
        if (s < 1) s = 1;
        ox = ((int)fb_width() - COLS * 8 * s) / 2; oy = ((int)fb_height() - ROWS * 16 * s) / 2;
        if (ox < 0) ox = 0;
        if (oy < 0) oy = 0;
    }
    uint32_t fg = palette[c >> 8 & 15], bg = palette[c >> 12];
    const uint8_t *g = font[c & 255];
    for (int j = 0; j < 16 * s; j++) {
        uint32_t py = (uint32_t)(oy + y * 16 * s + j);
        if (py >= fb_height()) return;
        volatile uint32_t *d = (volatile uint32_t *)fb + (uint64_t)py * pitch + ox + x * 8 * s;
        uint8_t row = g[j / s];
        for (int i = 0; i < 8 * s; i++)
            if ((uint32_t)(ox + x * 8 * s + i) < fb_width()) d[i] = row & (0x80 >> (i / s)) ? fg : bg;
    }
}

void scr_show(void) {
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            if (!all && cell[y][x] == shown[y][x]) continue;
            shown[y][x] = cell[y][x];
            if (!scr_blind) draw(x, y, cell[y][x]);
        }
    all = 0;
}

void scr_where(uint64_t *cells, uint64_t *fnt, uint64_t *pal) {
    *cells = (uint64_t)shown - KERNEL_VBASE; *fnt = (uint64_t)font - KERNEL_VBASE; *pal = (uint64_t)palette - KERNEL_VBASE;
}
