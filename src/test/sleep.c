/* Host regression test for the idle sleep: the Kindle suspends at once
 * without Keep on while asleep, stays up for the power button with it, and
 * suspends anyway once AWAKE_SECS have passed. Each suspend adds a Suspend
 * and a Resume line to battery.log. RAM framebuffer, mocked ioctl, a pipe
 * for the power button and scratch files for sysfs and the flags.
 * Usage: sleep <scratch dir> */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>

static char wifi_flag[512], awake_flag[512], power_state[512], battery_log[512], capacity[512];
#define SSH_WIFI_FLAG wifi_flag
#define SSH_AWAKE_FLAG awake_flag
#define POWER_STATE power_state
#define BATTERY_LOG battery_log
#define BATTERY_CAPACITY capacity
#define AWAKE_SECS 1

static int fixture_ioctl(int, unsigned long, ...);
#define ioctl fixture_ioctl
#include "../ui/ui.h"
#undef ioctl

static int fixture_ioctl(int fd, unsigned long request, ...) { (void)fd; (void)request; return 0; }

static unsigned checks;
static void check(int ok, const char *what) {
    ++checks;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

static void put(const char *path, const char *s) {
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); exit(2); }
    fputs(s, f);
    fclose(f);
}

static void get(const char *path, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    size_t k = f ? fread(out, 1, n - 1, f) : 0;
    out[k] = 0;
    if (f) fclose(f);
}

static int press[2];
static void press_power(void) {
    struct input_event ev = {.type = EV_KEY, .code = KEY_POWER, .value = 1};
    if (write(press[1], &ev, sizeof ev) != (ssize_t)sizeof ev) exit(2);
}

/* Sleeps once from a clean log and state file; returns the seconds asleep. */
static double sleep_once(char *log, size_t n) {
    put(power_state, "");
    put(battery_log, "");
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    sleep_now();
    clock_gettime(CLOCK_MONOTONIC, &b);
    get(battery_log, log, n);
    return (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
}

/* Two lines, "<now> 57 Suspend" then "<now> 57 Resume". */
static int suspend_logged(const char *log) {
    long t1, t2, now = time(0);
    int p1, p2;
    char s1[16], s2[16], end;
    return sscanf(log, "%ld %d %15s %ld %d %15s %c", &t1, &p1, s1, &t2, &p2, s2, &end) == 6 &&
           p1 == 57 && p2 == 57 && !strcmp(s1, "Suspend") && !strcmp(s2, "Resume") &&
           now - t1 <= 5 && t1 <= t2 && t2 <= now;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    snprintf(wifi_flag, sizeof wifi_flag, "%s/ssh-wifi", argv[1]);
    snprintf(awake_flag, sizeof awake_flag, "%s/ssh-wifi.awake", argv[1]);
    snprintf(power_state, sizeof power_state, "%s/state", argv[1]);
    snprintf(battery_log, sizeof battery_log, "%s/battery.log", argv[1]);
    snprintf(capacity, sizeof capacity, "%s/capacity", argv[1]);
    put(capacity, "57\n");

    board_is_pw4 = 0; /* no wlan down and up around the suspend */
    W = 1072; H = 1448; PITCH = 1088;
    fb = calloc((size_t)PITCH, H);
    if (!fb || pipe2(press, O_NONBLOCK)) return 2;
    keyfd = press[0];
    char log[512], state[64];

    double t = sleep_once(log, sizeof log);
    get(power_state, state, sizeof state);
    check(!strcmp(state, "mem\n"), "without the flags it suspends");
    check(t < AWAKE_SECS, "without the flags it suspends at once");
    check(suspend_logged(log), "a suspend logs Suspend and Resume with the battery");

    put(wifi_flag, "");
    put(awake_flag, "");
    press_power();
    t = sleep_once(log, sizeof log);
    get(power_state, state, sizeof state);
    check(!state[0] && !log[0], "keep on while asleep: the power button wakes it without a suspend");
    check(t < AWAKE_SECS, "the power button wakes it at once");

    t = sleep_once(log, sizeof log);
    get(power_state, state, sizeof state);
    check(t >= AWAKE_SECS && t < AWAKE_SECS + 2, "keep on while asleep stays up for AWAKE_SECS");
    check(!strcmp(state, "mem\n"), "then it suspends anyway");
    check(suspend_logged(log), "and logs that suspend");

    /* The kernel refuses (a directory can't be opened for writing): the
     * Kindle waits for the button, and the log still has its pair. */
    unlink(awake_flag);
    unlink(power_state);
    if (mkdir(power_state, 0700)) return 2;
    put(battery_log, "");
    press_power();
    sleep_now();
    get(battery_log, log, sizeof log);
    check(suspend_logged(log), "a refused suspend still logs Suspend and Resume");
    rmdir(power_state);

    unlink(capacity);
    sleep_once(log, sizeof log);
    check(!log[0], "no battery reading, no log line");

    free(fb);
    printf("PASS sleep: %u checks; no physical device validation\n", checks);
    return 0;
}
