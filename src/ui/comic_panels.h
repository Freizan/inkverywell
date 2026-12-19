/* comic_panels.h: finds the panels on a comic page (CBZ/CBT) by cutting it
 * along its gutters, first into rows and then into columns, recursively, in
 * reading order. Gutters can be white or black; the page border says which.
 * Works on a small greyscale page render, so this header is host-testable
 * with synthetic images. */
#ifndef COMIC_PANELS_H
#define COMIC_PANELS_H

typedef struct { int w, h; unsigned char *px; } image;

/* ---- comic panels ----------------------------------------------------------------- */

/* Finds the panels on a comic page by cutting it along its gutters, the
 * blank strips between panels: first into rows, then each row into
 * columns, and again inside those, so the order is the reading order (top
 * to bottom, left to right). Gutters can be white or black; the page's
 * border says which. Works on a small render, in its pixels. */
#define PN_MAX 23
typedef struct { int x0, y0, x1, y1; } pbox;
static const unsigned char *pn_px;
static int pn_w, pn_dark, pn_gap;
static pbox pn_out[64];
static int pn_n;

static int pn_ink(int x, int y) { int v = pn_px[y * pn_w + x]; return pn_dark ? v > 60 : v < 225; }
static int pn_count(int vertical, int i, int a0, int a1) {
    int n = 0;
    for (int k = a0; k < a1; k++) n += vertical ? pn_ink(i, k) : pn_ink(k, i);
    return n;
}

/* Shrinks a box to the ink inside it. 0 when nothing worth showing is left. */
static int pn_trim(pbox *b) {
    int tw = (b->x1 - b->x0) / 100, th = (b->y1 - b->y0) / 100;
    while (b->y0 < b->y1 && pn_count(0, b->y0, b->x0, b->x1) <= tw) b->y0++;
    while (b->y1 > b->y0 && pn_count(0, b->y1 - 1, b->x0, b->x1) <= tw) b->y1--;
    while (b->x0 < b->x1 && pn_count(1, b->x0, b->y0, b->y1) <= th) b->x0++;
    while (b->x1 > b->x0 && pn_count(1, b->x1 - 1, b->y0, b->y1) <= th) b->x1--;
    return b->x1 - b->x0 > 6 && b->y1 - b->y0 > 6;
}

static void pn_cut(pbox b, int vertical, int depth) {
    if (!pn_trim(&b)) return;
    for (int pass = 0; pass < 2; pass++, vertical = !vertical) {
        int a0 = vertical ? b.x0 : b.y0, a1 = vertical ? b.x1 : b.y1;
        int c0 = vertical ? b.y0 : b.x0, c1 = vertical ? b.y1 : b.x1;
        int tol = (c1 - c0) / 100; /* a balloon tail or a stray line may cross a gutter */
        int cuts[33], nc = 0, start = a0, run = 0;
        for (int i = a0; i < a1; i++) {
            if (pn_count(vertical, i, c0, c1) <= tol) { run++; continue; }
            if (run >= pn_gap && nc < 32) { cuts[nc++] = start; cuts[nc++] = i - run; start = i; }
            run = 0;
        }
        if (nc == 0 || depth >= 5) continue;
        if (nc < 32) { cuts[nc++] = start; cuts[nc++] = a1; }
        for (int k = 0; k + 1 < nc; k += 2) {
            pbox s = b;
            if (vertical) { s.x0 = cuts[k]; s.x1 = cuts[k + 1]; } else { s.y0 = cuts[k]; s.y1 = cuts[k + 1]; }
            pn_cut(s, !vertical, depth + 1);
        }
        return;
    }
    if (pn_n < (int)(sizeof pn_out / sizeof *pn_out)) pn_out[pn_n++] = b;
}

/* Fills out[] with the panels of a w x h grey image in reading order and
 * returns how many. Fewer than 2 means the page is best seen whole. */
static int find_panels(const image *t, pbox *out) {
    long edge = 0, ne = 0;
    for (int x = 0; x < t->w; x++) { edge += t->px[x] + t->px[(t->h - 1) * t->w + x]; ne += 2; }
    for (int y = 0; y < t->h; y++) { edge += t->px[y * t->w] + t->px[y * t->w + t->w - 1]; ne += 2; }
    pn_px = t->px; pn_w = t->w; pn_dark = edge / ne < 110;
    pn_gap = (t->w > t->h ? t->w : t->h) / 150;
    if (pn_gap < 2) pn_gap = 2;
    pn_n = 0;
    pbox page = {0, 0, t->w, t->h};
    pn_cut(page, 0, 0);
    if (pn_n < 2) return 0;
    /* Specks (a sound effect between panels, a page number) join the panel
     * before them instead of getting a screen of their own. */
    long area = 0;
    for (int i = 0; i < pn_n; i++) area += (long)(pn_out[i].x1 - pn_out[i].x0) * (pn_out[i].y1 - pn_out[i].y0);
    int n = 0;
    for (int i = 0; i < pn_n; i++) {
        pbox b = pn_out[i];
        long a = (long)(b.x1 - b.x0) * (b.y1 - b.y0);
        int tiny = a * 33 < area;
        if (tiny && (n > 0 || i + 1 < pn_n)) {
            pbox *m = n > 0 ? &out[n - 1] : &pn_out[i + 1];
            if (b.x0 < m->x0) m->x0 = b.x0;
            if (b.y0 < m->y0) m->y0 = b.y0;
            if (b.x1 > m->x1) m->x1 = b.x1;
            if (b.y1 > m->y1) m->y1 = b.y1;
            continue;
        }
        if (n < PN_MAX) out[n++] = b;
    }
    return n >= 2 ? n : 0;
}
#endif
