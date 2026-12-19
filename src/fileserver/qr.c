/* qr.c: QR Code byte-mode encoder, versions 1 to 5, error correction L.
 * Self-contained so the daemon and the Kindle UI can draw a QR without any
 * extra library or network service. */
#include "qr.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int DATA_CW[5] = {19, 34, 55, 80, 108};
static const int EC_CW[5] = {7, 10, 15, 20, 26};
static const int ALIGN_N[5] = {0, 2, 2, 2, 2};
static const int ALIGN_POS[5][2] = {{0, 0}, {6, 18}, {6, 22}, {6, 26}, {6, 30}};

static unsigned char gf_mul(unsigned char a, unsigned char b) {
    unsigned x = a, y = b, r = 0;
    while (y) {
        if (y & 1) r ^= x;
        y >>= 1;
        x <<= 1;
        if (x & 0x100) x ^= 0x11d;
    }
    return (unsigned char)r;
}

static int rs_encode(const unsigned char *data, int len, int ec_len, unsigned char *out) {
    unsigned char gen[64];
    int glen = 1;
    gen[0] = 1;
    for (int i = 0; i < ec_len; i++) {
        unsigned char root = 1;
        for (int k = 0; k < i; k++) root = gf_mul(root, 2);
        unsigned char next[65];
        memset(next, 0, sizeof next);
        for (int j = 0; j < glen; j++) {
            next[j] ^= gen[j];
            next[j + 1] ^= gf_mul(gen[j], root);
        }
        glen++;
        memcpy(gen, next, (size_t)glen);
    }
    unsigned char rem[64];
    memset(rem, 0, sizeof rem);
    for (int i = 0; i < len; i++) {
        unsigned char factor = data[i] ^ rem[0];
        for (int j = 0; j < ec_len - 1; j++) rem[j] = rem[j + 1] ^ gf_mul(gen[j + 1], factor);
        rem[ec_len - 1] = gf_mul(gen[ec_len], factor);
    }
    memcpy(out, rem, (size_t)ec_len);
    return 0;
}

typedef struct {
    int size;
    unsigned char mod[FS_QR_MAX][FS_QR_MAX];
    unsigned char func[FS_QR_MAX][FS_QR_MAX];
} grid;

static void set_func(grid *g, int x, int y, int dark) {
    if (x < 0 || y < 0 || x >= g->size || y >= g->size) return;
    g->func[y][x] = 1;
    g->mod[y][x] = (unsigned char)(dark != 0);
}

static void draw_finder(grid *g, int cx, int cy) {
    for (int dy = -1; dy <= 7; dy++)
        for (int dx = -1; dx <= 7; dx++) {
            int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= g->size || y >= g->size) continue;
            int dark = 0;
            if (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) {
                int d = dx < 3 ? 3 - dx : dx - 3;
                int e = dy < 3 ? 3 - dy : dy - 3;
                int m = d > e ? d : e;
                dark = m != 2;
            }
            set_func(g, x, y, dark);
        }
}

static void draw_alignment(grid *g, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            int m = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            set_func(g, cx + dx, cy + dy, m != 1);
        }
}

static void draw_timing(grid *g) {
    for (int i = 8; i < g->size - 8; i++) {
        set_func(g, i, 6, i % 2 == 0);
        set_func(g, 6, i, i % 2 == 0);
    }
}

static void draw_format(grid *g, int mask) {
    /* Error correction L has format bits 01. */
    int data = (1 << 3) | (mask & 7);
    int rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    int bits = ((data << 10) | rem) ^ 0x5412;
    for (int i = 0; i <= 5; i++) set_func(g, 8, i, (bits >> i) & 1);
    set_func(g, 8, 7, (bits >> 6) & 1);
    set_func(g, 8, 8, (bits >> 7) & 1);
    set_func(g, 7, 8, (bits >> 8) & 1);
    for (int i = 9; i < 15; i++) set_func(g, 14 - i, 8, (bits >> i) & 1);
    for (int i = 0; i < 8; i++) set_func(g, g->size - 1 - i, 8, (bits >> i) & 1);
    for (int i = 8; i < 15; i++) set_func(g, 8, g->size - 15 + i, (bits >> i) & 1);
    set_func(g, 8, g->size - 8, 1);
}

static int mask_bit(int mask, int x, int y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (y / 2 + x / 3) % 2 == 0;
    case 5: return (x * y) % 2 + (x * y) % 3 == 0;
    case 6: return ((x * y) % 2 + (x * y) % 3) % 2 == 0;
    case 7: return ((x + y) % 2 + (x * y) % 3) % 2 == 0;
    default: return 0;
    }
}

static int penalty(const grid *g) {
    int size = g->size, score = 0;
    for (int y = 0; y < size; y++) {
        int run = 1;
        for (int x = 1; x < size; x++) {
            if (g->mod[y][x] == g->mod[y][x - 1]) run++;
            else { if (run >= 5) score += 3 + (run - 5); run = 1; }
        }
        if (run >= 5) score += 3 + (run - 5);
    }
    for (int x = 0; x < size; x++) {
        int run = 1;
        for (int y = 1; y < size; y++) {
            if (g->mod[y][x] == g->mod[y - 1][x]) run++;
            else { if (run >= 5) score += 3 + (run - 5); run = 1; }
        }
        if (run >= 5) score += 3 + (run - 5);
    }
    for (int y = 0; y < size - 1; y++)
        for (int x = 0; x < size - 1; x++) {
            unsigned char c = g->mod[y][x];
            if (g->mod[y][x + 1] == c && g->mod[y + 1][x] == c && g->mod[y + 1][x + 1] == c) score += 3;
        }
    for (int y = 0; y < size; y++) {
        for (int x = 0; x <= size - 11; x++) {
            int a = 1, b = 1;
            static const unsigned char pat[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
            for (int i = 0; i < 11; i++) {
                if (g->mod[y][x + i] != pat[i]) a = 0;
                if (g->mod[y][x + i] != pat[10 - i]) b = 0;
            }
            if (a) score += 40;
            if (b) score += 40;
        }
    }
    for (int x = 0; x < size; x++) {
        for (int y = 0; y <= size - 11; y++) {
            int a = 1, b = 1;
            static const unsigned char pat[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
            for (int i = 0; i < 11; i++) {
                if (g->mod[y + i][x] != pat[i]) a = 0;
                if (g->mod[y + i][x] != pat[10 - i]) b = 0;
            }
            if (a) score += 40;
            if (b) score += 40;
        }
    }
    int dark = 0;
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) dark += g->mod[y][x];
    int total = size * size;
    int pct = dark * 100 / total;
    int d = pct > 50 ? pct - 50 : 50 - pct;
    score += (d / 5) * 10;
    return score;
}

int qr_encode(const char *text, fs_qr *out) {
    if (!text || !out) return -1;
    size_t len = strlen(text);
    int vi = -1;
    for (int i = 0; i < 5; i++) {
        if ((int)len <= DATA_CW[i] - 2) { vi = i; break; }
    }
    if (vi < 0) return -1;
    int size = 17 + 4 * (vi + 1);
    int total_cw = DATA_CW[vi] + EC_CW[vi];
    unsigned char data[128], codewords[160];
    memset(data, 0, sizeof data);
    int bitpos = 0;
#define PUTBITS(val, n) do { for (int _i = (n) - 1; _i >= 0; _i--) { if (((val) >> _i) & 1) data[bitpos >> 3] |= (unsigned char)(1 << (7 - (bitpos & 7))); bitpos++; } } while (0)
    PUTBITS(4, 4); /* byte mode */
    PUTBITS((int)len, 8);
    for (size_t i = 0; i < len; i++) PUTBITS((unsigned char)text[i], 8);
    int max_bits = DATA_CW[vi] * 8;
    for (int i = 0; i < 4 && bitpos < max_bits; i++) bitpos++;
    while (bitpos & 7) bitpos++;
    int cw = bitpos >> 3;
    unsigned char pad = 0xEC;
    while (cw < DATA_CW[vi]) { data[cw++] = pad; pad = pad == 0xEC ? 0x11 : 0xEC; }
#undef PUTBITS
    memcpy(codewords, data, (size_t)DATA_CW[vi]);
    rs_encode(data, DATA_CW[vi], EC_CW[vi], codewords + DATA_CW[vi]);
    (void)total_cw;

    grid base;
    memset(&base, 0, sizeof base);
    base.size = size;
    draw_finder(&base, 0, 0);
    draw_finder(&base, size - 7, 0);
    draw_finder(&base, 0, size - 7);
    draw_timing(&base);
    for (int i = 0; i < ALIGN_N[vi]; i++)
        for (int j = 0; j < ALIGN_N[vi]; j++) {
            int cx = ALIGN_POS[vi][i], cy = ALIGN_POS[vi][j];
            if ((cx == 6 && cy == 6) || (cx == 6 && cy == size - 7) || (cx == size - 7 && cy == 6)) continue;
            draw_alignment(&base, cx, cy);
        }
    draw_format(&base, 0);

    int total_bits = total_cw * 8;
    int bitidx = 0;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < size; vert++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                int upward = ((right + 1) & 2) == 0;
                int y = upward ? size - 1 - vert : vert;
                if (base.func[y][x]) continue;
                int bit = 0;
                if (bitidx < total_bits) bit = (codewords[bitidx >> 3] >> (7 - (bitidx & 7))) & 1;
                bitidx++;
                base.mod[y][x] = (unsigned char)bit;
            }
        }
    }

    int best_mask = 0, best_score = -1;
    grid best;
    memset(&best, 0, sizeof best);
    for (int m = 0; m < 8; m++) {
        grid cand = base;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                if (!cand.func[y][x] && mask_bit(m, x, y)) cand.mod[y][x] ^= 1;
        draw_format(&cand, m);
        int sc = penalty(&cand);
        if (best_score < 0 || sc < best_score) { best_score = sc; best = cand; best_mask = m; }
    }
    (void)best_mask;
    out->version = vi + 1;
    out->size = size;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) out->module[y][x] = best.mod[y][x];
    return 0;
}

void qr_print_ascii(const fs_qr *q) {
    /* Two characters per module, with the four-module quiet zone. */
    for (int y = -4; y < q->size + 4; y++) {
        for (int x = -4; x < q->size + 4; x++) {
            int dark = x >= 0 && y >= 0 && x < q->size && y < q->size && q->module[y][x];
            fputs(dark ? "##" : "  ", stdout);
        }
        fputc('\n', stdout);
    }
}
