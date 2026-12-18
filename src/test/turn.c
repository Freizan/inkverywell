/* Host regression test for a turned screen (Books' Orientation): a pixel
 * drawn in the canvas lands on the panel a quarter turn round, refresh()
 * sends the panel's rectangle, and a touch on the panel comes back as the
 * canvas point under the finger. RAM framebuffer and mocked ioctl.
 * Usage: turn */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

static int fixture_ioctl(int, unsigned long, ...);
#define ioctl fixture_ioctl
#include "../ui/eink.h"
#undef ioctl

static struct mxcfb_rect region;

static int fixture_ioctl(int fd, unsigned long request, ...) {
    (void)fd;
    va_list args;
    va_start(args, request);
    void *arg = va_arg(args, void *);
    va_end(args);
    if (request == MXCFB_SEND_UPDATE_PW4) region = ((struct mxcfb_update_data_pw4 *)arg)->region;
    return 0;
}

static unsigned checks;
static void check(int ok, const char *what) {
    ++checks;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

/* The panel: the PW4's 1072 x 1448, with a pitch wider than a row. */
enum { PW = 1072, PH = 1448, PP = 1088 };
static unsigned char *panel;

static int sent(unsigned left, unsigned top, unsigned width, unsigned height) {
    return region.left == left && region.top == top && region.width == width && region.height == height;
}

static event touched(int x, int y) {
    evq_head = evq_tail = 0;
    evq_push((event){EV_TAP, x, y, x, y});
    return evq[evq_head];
}

int main(void) {
    board_is_pw4 = 1;
    pw4_release = 1;
    W = PW; H = PH; PITCH = PP;
    panel = fb = calloc((size_t)PP, PH);
    if (!fb) return 2;
    flip(); /* the app's first page flashes, as upright */
    flash_pages = 100; /* so no update below turns into the periodic flash */

    /* Turned right (clockwise): the panel's left edge is the top of the
     * page, so the page's top-left corner is the panel's bottom-left. */
    screen_turn(TURNED_RIGHT);
    check(W == PH && H == PW && PITCH == PH && fb != panel, "the canvas is the panel lying down");
    check(fb[0] == WHITE && fb[(size_t)W * H - 1] == WHITE, "a new canvas starts white");
    fb[0] = 0x11;            /* page top-left */
    fb[W - 1] = 0x22;        /* page top-right */
    fb[30 * PITCH + 10] = 0x33; /* 10 across, 30 down */
    refresh(0, 0, W, H, WF_GC16, 0, 0);
    check(panel[(PH - 1) * PP + 0] == 0x11, "page top-left is the panel's bottom-left");
    check(panel[0] == 0x22, "page top-right is the panel's top-left");
    check(panel[(PH - 1 - 10) * PP + 30] == 0x33, "across the page is up the panel, down it is right");
    check(sent(0, 0, PW, PH), "a whole page is the whole panel");

    /* a strip along the page's bottom is a strip down the panel's right */
    refresh(100, H - 58, 400, 58, WF_GC16, 0, 0);
    check(sent(PW - 58, PH - 500, 58, 400), "a part of the page is the same part of the panel");
    check(touched(0, PH - 1).x == 0 && touched(0, PH - 1).y == 0, "a touch at the panel's bottom-left is the page's top-left");
    event e = touched(30, PH - 1 - 10);
    check(e.x == 10 && e.y == 30 && e.ux == 10 && e.uy == 30, "a touch lands where it was drawn");

    /* Turned left: the panel's right edge is the top of the page. */
    screen_turn(TURNED_LEFT);
    check(W == PH && H == PW, "still lying down");
    fb[30 * PITCH + 10] = 0x44;
    refresh(10, 30, 1, 1, WF_GC16, 0, 0);
    check(panel[10 * PP + (PW - 1 - 30)] == 0x44, "turned left: across is down the panel, down it is left");
    check(sent(PW - 1 - 30, 10, 1, 1), "a pixel is one pixel");
    refresh(100, 200, 300, 40, WF_GC16, 0, 0);
    check(sent(PW - 240, 100, 40, 300), "turned left: a part of the page is the same part of the panel");
    e = touched(PW - 1 - 30, 10);
    check(e.x == 10 && e.y == 30, "turned left: a touch lands where it was drawn");

    /* upright again: the panel itself, and touches as they come */
    screen_turn(UPRIGHT);
    check(fb == panel && W == PW && H == PH && PITCH == PP, "upright draws on the panel again");
    e = touched(30, 10);
    check(e.x == 30 && e.y == 10, "upright touches are not turned");
    refresh(5, 6, 7, 8, WF_GC16, 0, 0);
    check(sent(5, 6, 7, 8), "upright updates are not turned");

    free(turned_fb);
    free(panel);
    printf("PASS turned screen: %u checks; no physical device validation\n", checks);
    return 0;
}
