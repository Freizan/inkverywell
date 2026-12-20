/* mupdf_client.h: the persistent `mutool run render.js` helper behind Books.
 * Commands and answers are tab-separated lines carried over a pseudo-terminal
 * (stdio buffers on a pipe until mutool exits); the helper is restarted and
 * the open document/layout replayed if it crashes or hangs. MUPDF_BIN and
 * MUPDF_RENDER_JS can be overridden for host tests with a stub mutool. */
#ifndef MUPDF_CLIENT_H
#define MUPDF_CLIENT_H
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#ifndef MUPDF_BIN
#define MUPDF_BIN "mutool"
#endif
#ifndef MUPDF_RENDER_JS
#define MUPDF_RENDER_JS "/usr/local/share/inkwell/render.js"
#endif
#ifndef HELPER_TIMEOUT_MS
#define HELPER_TIMEOUT_MS 180000
#endif

/* ---- the render helper ----------------------------------------------------------- */

static int rin = -1, rout = -1;
static pid_t rpid;
static char rbuf[65536];
static int rlen;

/* MuPDF's answers go through a pseudo-terminal rather than a pipe: on a
 * pipe the C library holds output back in a buffer, and later answers only
 * arrived when mutool quit. A terminal is flushed at every line. */
static void helper_start(void) {
    int to[2], m, sl;
    if (pipe(to) || openpty(&m, &sl, 0, 0, 0)) return;
    struct termios t;
    tcgetattr(sl, &t);
    cfmakeraw(&t);
    tcsetattr(sl, TCSANOW, &t);
    rpid = fork();
    if (rpid == 0) {
        dup2(to[0], 0);
        dup2(sl, 1);
        close(to[1]);
        close(m);
        close(sl);
        int null = open("/dev/null", O_WRONLY);
        dup2(null, 2);
        execlp(MUPDF_BIN, "mutool", "run", MUPDF_RENDER_JS, (char *)0);
        _exit(127);
    }
    close(to[0]);
    close(sl);
    rin = to[1];
    rout = m;
    rlen = 0;
}
static void helper_stop(void) {
    if (rin >= 0) close(rin);
    if (rout >= 0) close(rout);
    /* SIGKILL, since this also ends a helper that has hung */
    if (rpid > 0) { kill(rpid, SIGKILL); waitpid(rpid, 0, 0); }
    rin = rout = -1;
    rpid = 0;
}

/* How long one answer may take. It only has to catch a hung helper, so it
 * is generous. Opening and laying out a book have no limit, as before: a
 * long EPUB on this processor can take minutes, and that is not a hang. */
static int helper_timeout = HELPER_TIMEOUT_MS;

static int helper_line(char *out, int n) {
    for (;;) {
        char *nl = memchr(rbuf, '\n', rlen);
        if (nl) {
            int len = nl - rbuf;
            snprintf(out, n, "%.*s", len, rbuf);
            memmove(rbuf, nl + 1, rlen - len - 1);
            rlen -= len + 1;
            return 1;
        }
        if (rlen >= (int)sizeof rbuf - 1) rlen = 0;
        struct pollfd p = {rout, POLLIN, 0};
        int got;
        do got = rout < 0 ? -1 : poll(&p, 1, helper_timeout); while (got < 0 && errno == EINTR);
        if (got <= 0) return 0;
        int r = read(rout, rbuf + rlen, sizeof rbuf - 1 - rlen);
        if (r <= 0) return 0;
        rlen += r;
    }
}

/* One command and its answer: 1 for ok, 0 for an error answer, -1 when the
 * helper is gone or stopped answering. */
static int ask_once(char *reply, int n, const char *cmd) {
    reply[0] = 0;
    if (rin < 0 || write(rin, cmd, strlen(cmd)) < 0) return -1;
    if (!helper_line(reply, n)) return -1;
    return !strncmp(reply, "ok", 2);
}

/* The open document and its layout, replayed into a new helper. */
static char last_open[1200], last_layout[1200];

/* Sends one command and reads the answer. Returns 1 when it starts with ok.
 * MuPDF can crash or hang on a damaged file. The helper is then started
 * again, with the open book reopened, and the command tried once more, so
 * one bad page or book doesn't leave every other one unreadable. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static int ask(char *reply, int n, const char *fmt, ...);
static int ask(char *reply, int n, const char *fmt, ...) {
    char cmd[1200];
    va_list ap;
    va_start(ap, fmt);
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
#endif
    vsnprintf(cmd, sizeof cmd - 1, fmt, ap);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    va_end(ap);
    strcat(cmd, "\n");
    int is_open = !strncmp(cmd, "open\t", 5), is_layout = !strncmp(cmd, "layout\t", 7);
    helper_timeout = is_open || is_layout ? -1 : HELPER_TIMEOUT_MS;
    int r = ask_once(reply, n, cmd);
    if (r < 0) {
        char tmp[256];
        fprintf(stderr, "books: render helper failed, restarting it\n");
        helper_stop();
        helper_start();
        rlen = 0;
        /* A book that broke the helper while opening would only do it
         * again, so that is not retried. The fresh helper serves the next. */
        int t = helper_timeout;
        helper_timeout = -1; /* reopening is an open and a layout */
        if (is_open) r = -1;
        else if (last_open[0] && ask_once(tmp, sizeof tmp, last_open) != 1) r = -1;
        else if (!is_layout && last_layout[0] && ask_once(tmp, sizeof tmp, last_layout) != 1) r = -1;
        else { helper_timeout = t; r = ask_once(reply, n, cmd); }
    }
    if (r == 1 && is_open) { snprintf(last_open, sizeof last_open, "%s", cmd); last_layout[0] = 0; }
    if (r == 1 && is_layout) snprintf(last_layout, sizeof last_layout, "%s", cmd);
    return r == 1;
}
#endif
