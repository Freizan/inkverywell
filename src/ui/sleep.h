/* sleep.h: the sleep screen and suspend, shared by every app. Included by
 * ui.h, which also makes it the idle hook, so any app goes to sleep after
 * IDLE_SECS without a touch and wakes with its page as it was. */
#ifndef SLEEP_H
#define SLEEP_H
#include "eink.h"
#include "gfx.h"
#include "i18n.h"
#include <math.h>
#include <sys/wait.h>

#define SLEEP_LIGHT LIGHT_FILE("brightness")
/* The SSH app's flags: SSH over Wi-Fi is on, and should keep working while
 * the Kindle sleeps. A suspended Kindle can't answer, so it then only looks
 * asleep, but only for AWAKE_SECS: a flag left on would otherwise drain a
 * percent or two an hour all night. A host test points these and the files
 * below at scratch files. */
#ifndef SSH_WIFI_FLAG
#define SSH_WIFI_FLAG "/mnt/us/linux/ssh-wifi"
#endif
#ifndef SSH_AWAKE_FLAG
#define SSH_AWAKE_FLAG "/mnt/us/linux/ssh-wifi.awake"
#endif
#ifndef AWAKE_SECS
#define AWAKE_SECS (2 * 3600)
#endif
#ifndef POWER_STATE
#define POWER_STATE "/sys/power/state"
#endif
#ifndef BATTERY_LOG
#define BATTERY_LOG "/mnt/us/linux/battery.log"
#endif
#ifndef BATTERY_CAPACITY
#define BATTERY_CAPACITY BATTERY_FILE("capacity")
#endif

static unsigned night_seed = 12345;
static unsigned night_rng(void) { night_seed = night_seed * 1103515245u + 12345u; return night_seed >> 8; }

/* Grey with ordered dithering between the panel's 16 levels, so gradients
 * come out smooth instead of banded. */
static inline unsigned char shade(int x, int y, int v) {
    int t = bayer8[(y & 7) * 8 + (x & 7)] * 4, l = (v * 15 + t) / 255;
    return (unsigned char)((l > 15 ? 15 : l) * 17);
}

static void draw_night(void) {
    int horizon = H - 330;
    for (int y = 0; y < H; y++) {
        int v = 18 + 70 * y / H;
        unsigned char *row = fb + y * PITCH;
        for (int x = 0; x < W; x++) row[x] = shade(x, y, v);
    }
    night_seed = (unsigned)time(0) / 3600;
    for (int i = 0; i < 160; i++) {
        float x = night_rng() % W, y = night_rng() % horizon, r = 1.2f + (night_rng() % 100) / 40.0f;
        disc(x, y, r, 0xF0);
        if (r > 3.2f) { line(x - r * 3, y, x + r * 3, y, 1.4f, 0xC0); line(x, y - r * 3, x, y + r * 3, 1.4f, 0xC0); }
    }
    /* a crescent moon: the lit disc minus a slightly offset shadow disc */
    float mx = W * 0.68f, my = 330, mr = 140, sx = mx + 58, sy = my - 40, sr = 128;
    for (int y = (int)(my - mr - 2); y <= (int)(my + mr + 2); y++)
        for (int x = (int)(mx - mr - 2); x <= (int)(mx + mr + 2); x++) {
            float lit = cover(hypotf(x + 0.5f - mx, y + 0.5f - my) - mr);
            float dark = cover(hypotf(x + 0.5f - sx, y + 0.5f - sy) - sr);
            blend(x, y, 0xF4, lit * (1 - dark));
        }
    /* two ranges of hills */
    float back[2 * 66], front[2 * 66];
    for (int i = 0; i <= 63; i++) {
        float x = W * i / 63.0f;
        back[2 * i] = x; back[2 * i + 1] = horizon + 40 - 70 * sinf(x / 170.0f + 1) - 40 * sinf(x / 61.0f);
        front[2 * i] = x; front[2 * i + 1] = horizon + 150 - 50 * sinf(x / 230.0f + 3) - 22 * sinf(x / 47.0f);
    }
    back[128] = W; back[129] = H; back[130] = 0; back[131] = H;
    front[128] = W; front[129] = H; front[130] = 0; front[131] = H;
    poly_fill(back, 66, 0x30);
    poly_fill(front, 66, BLACK);
    text_center(&f_ui_bold, 62, W / 2, H - 242, tr("Inkwell is asleep", "Inkwell est en veille"), 0xF0);
    text_center(&f_ui, 32, W / 2, H - 140, tr("press the power button to wake", "appuyez sur le bouton marche pour r\xC3\xA9veiller"), 0xB0);
}

/* With sleep_screen = yes in linux/dashboard.conf, the Dashboard is the
 * sleep screen. It draws itself into the page (the framebuffer is shared)
 * and exits 0; anything else, and the night sky is drawn instead. */
#define DASHBOARD_CONF "/mnt/us/linux/dashboard.conf"
static int draw_dashboard_sleep(void) {
    if (access(DASHBOARD_CONF, F_OK)) return 0;
    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/local/bin/dashboard", "dashboard", "--sleep", (char *)0);
        _exit(127);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid) return 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

/* Runs wlan up or down and waits for it ("up" returns at once). */
static int wlan(const char *arg) {
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_RDONLY);
        dup2(null, 0);
        /* The screen and input stay with the app, not with wpa_supplicant
         * and udhcpc, which wlan starts and which outlive it. */
        for (int fd = 3; fd < 256; fd++) close(fd);
        execl("/usr/local/bin/wlan", "wlan", arg, (char *)0);
        _exit(127);
    }
    int st;
    return pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static int stay_awake(void) {
    return (keyfd >= 0 || keyfd2 >= 0) && access(SSH_WIFI_FLAG, F_OK) == 0 && access(SSH_AWAKE_FLAG, F_OK) == 0;
}

/* Blocks until the power button is pressed (1), leaving touches unread, or
 * until timeout_ms has passed (0). A timeout below 0 waits for the button. */
static int wait_for_power(long timeout_ms) {
    long deadline = mono_ms() + timeout_ms;
    for (;;) {
        long left = timeout_ms < 0 ? -1 : deadline - mono_ms();
        if (timeout_ms >= 0 && left <= 0) return 0;
        struct pollfd p[2] = {{keyfd, POLLIN, 0}, {keyfd2, POLLIN, 0}};
        if (poll(p, 2, (int)left) > 0 && power_pressed()) return 1;
    }
}

/* A battery.log line as the Kindle suspends and as it wakes. own-init's
 * ten-minute samples stop while it is suspended, so without these a night
 * shows only its two ends. Synced, since the owner may have to reboot a
 * Kindle that doesn't come back. */
static void battery_note(const char *state) {
    char cap[8];
    board_read(BATTERY_CAPACITY, cap, sizeof cap);
    FILE *f = cap[0] ? fopen(BATTERY_LOG, "a") : 0;
    if (!f) return;
    fprintf(f, "%ld %s %s\n", (long)time(0), cap, state);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
}

/* Shows the sleep screen and suspends until the power button wakes us. */
static void sleep_panel(void) {
    int awake = stay_awake();
    if (!draw_dashboard_sleep()) draw_night();
    if (awake) text_center(&f_ui, 28, W / 2, H - 86, tr("SSH over Wi-Fi stays on for 2 hours", "SSH sur Wi-Fi reste actif pendant 2 heures"), 0x90);
    refresh_all();
    int light = -1;
    FILE *f = fopen(SLEEP_LIGHT, "r");
    if (f) { if (fscanf(f, "%d", &light) != 1) light = -1; fclose(f); }
    if ((f = fopen(SLEEP_LIGHT, "w"))) { fputs("0\n", f); fclose(f); }
    sync();
    int keys = keyfd >= 0 || keyfd2 >= 0;
    if (!awake || !wait_for_power(AWAKE_SECS * 1000L)) {
        /* Returns once the power button wakes us. The kernel can refuse
         * (a driver busy, or the USB cable in), and the write then fails
         * at once: stay on the sleep screen until the button instead of
         * waking straight back up. On PW4, suspend only after its Wi-Fi
         * driver has stopped, since leaving it loaded can break recovery. */
        int pw4 = board_pw4();
        int ok = !pw4 || wlan("down");
        if (ok) {
            /* Always a pair: a refused suspend logs both in the same second. */
            battery_note("Suspend");
            ok = (f = fopen(POWER_STATE, "w")) != 0;
            if (ok) { ok = fputs("mem\n", f) >= 0; ok = (fclose(f) == 0) && ok; }
            battery_note("Resume");
        }
        if (!ok && keys) wait_for_power(-1);
        if (pw4) wlan("up");
    }
    if (light >= 0 && (f = fopen(SLEEP_LIGHT, "w"))) { fprintf(f, "%d\n", light); fclose(f); }
}

/* The passcode's hash, when one is set (see lock.h). */
#ifndef PASSCODE_FILE
#define PASSCODE_FILE "/mnt/us/linux/passcode"
#endif

/* With a passcode set, the lock app asks for it, unless the Kindle slept
 * for less than the owner's grace (slept seconds, -1 to always ask). 1 lets
 * the owner in, 0 sends the Kindle back to sleep. Anything but the lock
 * app's "sleep again" (no lock app, a crash) lets the owner in rather than
 * locking them out of their own Kindle. */
static int unlocked(long slept) {
    if (access(PASSCODE_FILE, F_OK)) return 1;
    char secs[24];
    snprintf(secs, sizeof secs, "%ld", slept);
    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/local/bin/lock", "lock", secs, (char *)0);
        _exit(127);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid) return 1;
    return !WIFEXITED(st) || WEXITSTATUS(st) != 1;
}

/* Sleeps again until the passcode, if one is set, is typed. A sleep from
 * the lock screen always asks again. */
static void lock_now(long slept) {
    while (!unlocked(slept)) {
        input_drain(); /* the lock app already took the power button's press */
        sleep_panel();
        slept = -1;
    }
    input_drain(); /* the keypad's taps are queued for this app too */
}

/* Seconds on a clock that keeps counting while the Kindle is suspended. */
static long boot_secs(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_BOOTTIME, &t) != 0) return -1;
    return (long)t.tv_sec;
}

static void sleep_now(void) {
    /* Upright while asleep: the Dashboard draws its sleep screen straight
     * onto the panel, which a turned refresh would cover. */
    int turned = screen_turned;
    screen_turn(UPRIGHT);
    snapshot page = snap(0, 0, W, H);
    long asleep = boot_secs();
    sleep_panel();
    long awake = boot_secs();
    lock_now(asleep < 0 || awake < asleep ? -1 : awake - asleep);
    unsnap(&page);
    refresh_all();
    input_drain();
    idle_touch();
    screen_turn(turned);
}

__attribute__((constructor)) static void sleep_install(void) { idle_hook = sleep_now; }

#endif
