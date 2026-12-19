/* lock.h: the optional passcode, for the lock app and Settings. With one
 * set, the Kindle asks for it at boot and whenever it wakes, unless it slept
 * only a few minutes: home and sleep_now run the lock app (sleep.h).
 * Settings sets, changes and turns it off, and sets those minutes. Include
 * it after ui.h.
 *
 * Only a salted SHA-512 crypt hash is kept, in linux/passcode on the
 * Kindle's drive, the same way the SSH app keeps its password. An update
 * leaves linux/ alone, so the passcode stays. Deleting the file turns the
 * lock off, which is the way back in for an owner who forgot the code:
 * over SSH, or over USB after pressing the power button on the Inkwell
 * splash for one boot of the stock UI. That is also why this is only a
 * deterrent: the drive, SSH and the stock UI are not locked. */
#ifndef LOCK_H
#define LOCK_H
#include <crypt.h>

#define PASSCODE_MIN 4
#define PASSCODE_MAX 8
#define FREE_TRIES 5      /* wrong codes in a row before the keys wait */
#define LOCK_IDLE_MS 60000 /* the lock screen goes back to sleep after this */
/* The minutes the Kindle may sleep and wake again without the passcode, set
 * in Settings and kept next to it. 0 always asks. */
#ifndef GRACE_FILE
#define GRACE_FILE "/mnt/us/linux/passcode-grace"
#endif
#define GRACE_DEFAULT 5

/* 4 to 8 digits. */
static int passcode_valid(const char *code) {
    int n = (int)strlen(code);
    if (n < PASSCODE_MIN || n > PASSCODE_MAX) return 0;
    for (int i = 0; i < n; i++) if (code[i] < '0' || code[i] > '9') return 0;
    return 1;
}

/* Seconds the keys wait after the fails-th wrong code in a row: none for the
 * first few, then 30 seconds, doubling up to five minutes. */
static int passcode_delay(int fails) {
    if (fails < FREE_TRIES) return 0;
    int s = 30;
    for (int i = FREE_TRIES; i < fails && s < 300; i++) s *= 2;
    return s < 300 ? s : 300;
}

/* The saved hash, into hash. 1 when a passcode is set: no file, or one that
 * holds no SHA-512 crypt hash, means none. */
static int passcode_load(char *hash, int n) {
    FILE *f = fopen(PASSCODE_FILE, "r");
    hash[0] = 0;
    if (f) { if (fgets(hash, n, f)) hash[strcspn(hash, "\r\n")] = 0; fclose(f); }
    return strncmp(hash, "$6$", 3) == 0;
}

static int passcode_matches(const char *code, const char *hash) {
    const char *h = crypt(code, hash);
    return h && strcmp(h, hash) == 0;
}

/* Saves the hash of code with a new random salt. 0 when saved. */
static int passcode_save(const char *code) {
    static const char abc[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    unsigned char rnd[16];
    char salt[3 + 16 + 2];
    int fd = open("/dev/urandom", O_RDONLY), got = fd >= 0 ? (int)read(fd, rnd, sizeof rnd) : -1;
    if (fd >= 0) close(fd);
    if (got != (int)sizeof rnd) return -1;
    memcpy(salt, "$6$", 3);
    for (int i = 0; i < 16; i++) salt[3 + i] = abc[rnd[i] & 63];
    strcpy(salt + 19, "$");
    const char *hash = crypt(code, salt);
    if (!hash || strncmp(hash, "$6$", 3)) return -1;
    FILE *f = save_begin(PASSCODE_FILE);
    if (f) fprintf(f, "%s\n", hash);
    return save_end(f, PASSCODE_FILE, 1);
}

/* Wrong codes in a row, and the mono_ms() before which the keys stay off.
 * Kept in LOCK_STATE, so a wake or another app doesn't reset them. /run
 * empties at a reboot, which takes longer than any wait, and the monotonic
 * clock stops while the Kindle is suspended, so sleeping doesn't shorten a
 * wait. */
#ifndef LOCK_STATE
#define LOCK_STATE "/run/own/lock"
#endif
typedef struct { int fails; long until; } lock_state;

static lock_state lock_load(void) {
    lock_state s = {0, 0};
    FILE *f = fopen(LOCK_STATE, "r");
    if (f) { if (fscanf(f, "%d %ld", &s.fails, &s.until) != 2 || s.fails < 0) s = (lock_state){0, 0}; fclose(f); }
    return s;
}

static void lock_wrong(lock_state *s, long now) {
    s->fails++;
    s->until = now + passcode_delay(s->fails) * 1000L;
    FILE *f = fopen(LOCK_STATE, "w");
    if (f) { fprintf(f, "%d %ld\n", s->fails, s->until); fclose(f); }
}

static void lock_right(void) { unlink(LOCK_STATE); }

static int grace_load(void) {
    int m = GRACE_DEFAULT;
    FILE *f = fopen(GRACE_FILE, "r");
    if (f) { if (fscanf(f, "%d", &m) != 1 || m < 0 || m > 24 * 60) m = GRACE_DEFAULT; fclose(f); }
    return m;
}

static int grace_save(int minutes) {
    FILE *f = save_begin(GRACE_FILE);
    if (f) fprintf(f, "%d\n", minutes);
    return save_end(f, GRACE_FILE, 1);
}

/* 1 when a wake after slept seconds may skip the passcode: a short sleep,
 * and no wrong code since the last right one. slept is -1 at boot and after
 * the lock screen itself went to sleep, which always ask. */
static int lock_graced(long slept, int grace_minutes, int fails) {
    return slept >= 0 && fails == 0 && slept < grace_minutes * 60L;
}

static int passcode_clear(void) {
    int bad = unlink(PASSCODE_FILE) != 0 && errno != ENOENT;
    sync();
    return bad ? -1 : 0;
}

/* ---- the keypad ------------------------------------------------------------ */

#define PAD_MSG_Y 320
#define PAD_DOTS_Y 470
#define PAD_TOP 580
#define PAD_KEY_W 280
#define PAD_KEY_H 150
#define PAD_GAP 30

enum { PAD_DEL = 9, PAD_OK = 11 };
static const char *const pad_labels[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "del", "0", "OK"};

/* Keys in reading order: 1 to 9, then del, 0, OK. */
static rect pad_key(int i) {
    int x0 = (W - 3 * PAD_KEY_W - 2 * PAD_GAP) / 2;
    return (rect){x0 + i % 3 * (PAD_KEY_W + PAD_GAP), PAD_TOP + i / 3 * (PAD_KEY_H + PAD_GAP), PAD_KEY_W, PAD_KEY_H};
}

static void pad_keys(int off) {
    fill(0, PAD_TOP - 10, W, 4 * (PAD_KEY_H + PAD_GAP) + 10, WHITE);
    for (int i = 0; i < 12; i++) {
        rect r = pad_key(i);
        int ok = i == PAD_OK && !off, word = i == PAD_DEL || i == PAD_OK;
        rrect_fill(r.x, r.y, r.w, r.h, 22, ok ? BLACK : WHITE);
        rrect_line(r.x + 1.5f, r.y + 1.5f, r.w - 3, r.h - 3, 20.5f, 3, off ? 0xC0 : BLACK);
        int px = word ? 40 : 66;
        const char *label = i == PAD_DEL ? tr("del", "suppr") : i == PAD_OK ? "OK" : pad_labels[i];
        text_center(word ? &f_ui_bold : &f_ui, px, r.x + r.w / 2, r.y + (r.h - px) / 2 - px / 8, label,
                    ok ? WHITE : off ? 0xB0 : BLACK);
    }
}

static void pad_message(const char *msg) {
    fill(0, PAD_MSG_Y - 10, W, 70, WHITE);
    text_center(&f_ui, 38, W / 2, PAD_MSG_Y, msg, 0x30);
}

/* A dot for each digit typed. */
static void pad_dots(int n) {
    fill(0, PAD_DOTS_Y - 40, W, 80, WHITE);
    for (int i = 0; i < n; i++) disc(W / 2 + (i - (n - 1) / 2.0f) * 64, PAD_DOTS_Y, 18, BLACK);
}

/* The keys wait until mono_ms() reaches until, counting down. */
static void pad_wait_message(long until) {
    char msg[64];
    snprintf(msg, sizeof msg, (ui_lang() == LANG_FR ? "R\xC3\xA9" "essayez dans %ld s" : "Try again in %ld s"), (until - mono_ms() + 999) / 1000);
    pad_message(msg);
}

/* A full-screen keypad for a code of digits, into code (PASSCODE_MAX + 1
 * bytes). In Settings (settings set) the page has a back button and the
 * power button sleeps as anywhere else. Returns 1 for OK, 0 for back, and -1
 * when the lock screen should sleep again: the power button, or a minute
 * without a touch. Until mono_ms() reaches until, the keys are off. */
static int keypad(const char *title, const char *msg, char *code, int settings, long until) {
    int n = 0, off = mono_ms() < until;
    long touched = mono_ms();
    code[0] = 0;
    if (settings) header(title);
    else {
        fill(0, 0, W, H, WHITE);
        text_center(&f_serif_bold, 96, W / 2, 140, title, BLACK);
        text_center(&f_ui, 28, W / 2, H - 110, tr("Forgot it? See Passcode in the Inkwell README", "Code oubli\xC3\xA9 ? Voir Code d\'acc\xC3\xA8s dans le README Inkwell"), 0x70);
    }
    if (off) pad_wait_message(until);
    else pad_message(msg);
    pad_dots(0);
    pad_keys(off);
    flip_flash();
    for (;;) {
        long now = mono_ms(), idle_left = LOCK_IDLE_MS - (now - touched);
        if (!settings && idle_left <= 0) return -1;
        event e = input_wait(off ? 1000 - (int)((until - now) % 1000) : settings ? -1 : (int)idle_left);
        if (e.type == EV_NONE) {
            if (!off) continue;
            off = mono_ms() < until;
            if (off) pad_wait_message(until);
            else { pad_message(msg); pad_keys(0); }
            refresh(0, PAD_MSG_Y - 10, W, off ? 70 : H - PAD_MSG_Y, WF_GL16, 0, 0);
            continue;
        }
        if (e.type == EV_POWER) {
            if (!settings) return -1;
            sleep_now();
            continue;
        }
        touched = mono_ms();
        int chose = -1;
        for (int i = 0; i < 12; i++) if (hit(pad_key(i), e.x, e.y)) chose = i;
        if (e.type == EV_DOWN) {
            if (settings && hit(back_btn, e.x, e.y)) press_on(back_btn);
            else if (chose >= 0 && !off) press_on(pad_key(chose));
            continue;
        }
        if (e.type != EV_TAP) continue;
        if (settings && hit(back_btn, e.x, e.y)) { press_forget(); return 0; }
        press_off();
        if (chose < 0 || off) continue;
        if (chose == PAD_OK) {
            if (n) return 1;
            continue;
        }
        if (chose == PAD_DEL) { if (n) code[--n] = 0; }
        else if (n < PASSCODE_MAX) { code[n++] = pad_labels[chose][0]; code[n] = 0; } /* a digit key types its label */
        pad_dots(n);
        refresh(0, PAD_DOTS_Y - 40, W, 80, WF_GL16, 0, 0);
    }
}

#endif
