/* Host test for comic_panels.h on synthetic greyscale pages: a 2x2 white
 * gutter grid, a black-gutter spread and a single image with no panels. */
#include "../ui/comic_panels.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static image make_page(int w, int h, unsigned char bg) {
    image t = {w, h, malloc((size_t)w * h)};
    assert(t.px);
    memset(t.px, bg, (size_t)w * h);
    return t;
}

static void fill_rect(image *t, int x0, int y0, int x1, int y1, unsigned char v) {
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) t->px[y * t->w + x] = v;
}

int main(void) {
    pbox out[PN_MAX];
    image t = make_page(200, 300, 255);
    fill_rect(&t, 10, 10, 90, 140, 20);
    fill_rect(&t, 110, 10, 190, 140, 20);
    fill_rect(&t, 10, 160, 90, 290, 20);
    fill_rect(&t, 110, 160, 190, 290, 20);
    int n = find_panels(&t, out);
    assert(n == 4);
    assert(out[0].x1 < out[1].x0 && out[2].x1 < out[3].x0);
    assert(out[0].y1 < out[2].y0 && out[1].y1 < out[3].y0);
    assert(out[0].y0 <= 15 && out[0].x0 <= 15 && out[0].x1 >= 85 && out[0].y1 >= 135);
    assert(out[1].x0 >= 105 && out[1].x1 >= 185 && out[1].y1 >= 135);
    assert(out[2].y0 >= 155 && out[2].y1 >= 285);
    assert(out[3].x0 >= 105 && out[3].y0 >= 155 && out[3].y1 >= 285);
    free(t.px);

    t = make_page(200, 200, 0);
    fill_rect(&t, 20, 20, 80, 180, 230);
    fill_rect(&t, 120, 20, 180, 180, 230);
    n = find_panels(&t, out);
    assert(n == 2);
    assert(out[0].x1 <= out[1].x0 && out[0].x0 <= 25 && out[1].x0 >= 115);
    free(t.px);

    t = make_page(100, 100, 255);
    fill_rect(&t, 20, 20, 80, 80, 0);
    n = find_panels(&t, out);
    assert(n == 0);
    free(t.px);

    puts("PASS comic panels");
    return 0;
}
