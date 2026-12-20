/* files: Files over Wi-Fi. Starts and stops the simple local web server from
 * src/fileserver, shows its address, PIN, QR code and the time left before
 * it shuts down on inactivity. Leaving this screen stops the server. */
#include "ui.h"
#include "../fileserver/qr.h"
#include <ctype.h>
#include <signal.h>
#include <sys/wait.h>

#ifndef FILESERVER_BIN
#define FILESERVER_BIN "/usr/local/bin/fileserver"
#endif

/* ---- talking to fileserver ------------------------------------------------ */

/* Runs fileserver with one or two arguments and optionally captures stdout. */
static int helper_run(const char *a1, const char *a2, char *out, int outn) {
    int p[2] = {-1, -1};
    if (out && outn > 0) {
        out[0] = 0;
        if (pipe(p)) return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        if (p[0] >= 0) { close(p[0]); close(p[1]); }
        return -1;
    }
    if (pid == 0) {
        if (p[0] >= 0) {
            close(p[0]);
            dup2(p[1], 1);
            if (p[1] > 2) close(p[1]);
        }
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            if (!out) dup2(null, 1);
            dup2(null, 2);
            if (null > 2) close(null);
        }
        for (int fd = 3; fd < 256; fd++) close(fd);
        char *argv[5];
        int ac = 0;
        argv[ac++] = (char *)FILESERVER_BIN;
        if (a1) argv[ac++] = (char *)a1;
        if (a2) argv[ac++] = (char *)a2;
        argv[ac] = 0;
        execv(FILESERVER_BIN, argv);
        _exit(127);
    }
    if (p[1] >= 0) close(p[1]);
    int total = 0;
    if (p[0] >= 0) {
        for (;;) {
            if (total >= outn - 1) {
                char junk[128];
                if (read(p[0], junk, sizeof junk) <= 0) break;
                continue;
            }
            ssize_t r = read(p[0], out + total, (size_t)(outn - 1 - total));
            if (r <= 0) break;
            total += (int)r;
        }
        out[total] = 0;
        close(p[0]);
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ---- tiny JSON field readers for status --json ---------------------------- */

static int jstr(const char *json, const char *key, char *out, int n) {
    char pat[80];
    snprintf(pat, sizeof pat, "\"%s\":\"", key);
    const char *p = json ? strstr(json, pat) : NULL;
    if (!p) return -1;
    p += strlen(pat);
    int k = 0;
    while (*p && *p != '"' && k < n - 1) {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            out[k++] = c;
            p++;
        } else {
            out[k++] = *p++;
        }
    }
    out[k] = 0;
    return 0;
}

static long jnum(const char *json, const char *key) {
    char pat[80];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = json ? strstr(json, pat) : NULL;
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ') p++;
    return strtol(p, NULL, 10);
}

static int jbool(const char *json, const char *key) {
    char pat[80];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = json ? strstr(json, pat) : NULL;
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ') p++;
    return !strncmp(p, "true", 4);
}

/* ---- state ---------------------------------------------------------------- */

static int running, pin_required;
static char url[128], pin[16];
static long remaining, idle_s, lib_files;
static time_t next_poll;

static void read_state(void) {
    char json[2048];
    if (helper_run("status", "--json", json, sizeof json) < 0) json[0] = 0;
    /* Polling the binary is expensive on the Kindle; only do it every 5 s. */
    next_poll = time(0) + 5;
    char state[32] = "stopped";
    jstr(json, "state", state, sizeof state);
    running = !strcmp(state, "running");
    url[0] = pin[0] = 0;
    jstr(json, "pin", pin, sizeof pin);
    pin_required = jbool(json, "pin_required");
    if (running) {
        jstr(json, "url", url, sizeof url);
        remaining = jnum(json, "remaining_s");
        idle_s = jnum(json, "idle_s");
        const char *lib = strstr(json, "\"library\":");
        lib_files = lib ? jnum(lib, "files") : 0;
    } else {
        remaining = idle_s = lib_files = 0;
    }
}

/* ---- drawing -------------------------------------------------------------- */

#define STATE_Y 180
#define CARD_Y 320
#define CARD_H 285
#define ROW_H 58
#define ROW_Y(r) (CARD_Y + 30 + (r) * ROW_H)
#define COUNT_Y ROW_Y(2)
#define QR_Y 635
#define QR_MAX 360
#define CAPTION_Y 1025
#define POWER_Y 1085
#define PINBTN_Y 1215
#define HINT_Y 1338

static rect power_btn, change_btn, toggle_btn;
static int on;

static void fmt_countdown(char *out, int n) {
    long s = remaining;
    if (s < 0) s = 0;
    snprintf(out, n, "%ld:%02ld left", s / 60, s % 60);
}

static void card_row(int y, const char *k, const char *v, unsigned char ink) {
    char fit[120];
    text(&f_ui, 30, MARGIN + 34, y, k, 0x70);
    text_fit(&f_ui_bold, 30, v, W - 2 * MARGIN - 270, fit, sizeof fit);
    text_right(&f_ui_bold, 30, W - MARGIN - 34, y, fit, ink);
}

static void draw_card_row(int row) {
    int y = ROW_Y(row);
    unsigned char ink = on ? BLACK : 0x90;
    if (row == 0) {
        card_row(y, tr("Address", "Adresse"), url[0] ? url : (on ? tr("waiting for Wi-Fi", "en attente du Wi-Fi") : tr("not running", "arr\xC3\xAAt\xC3\xA9")), ink);
    } else if (row == 1) {
        card_row(y, "PIN", pin_required ? (pin[0] ? pin : "...") : (on ? tr("not required", "non requis") : tr("off", "d\xC3\xA9sactiv\xC3\xA9")), ink);
    } else if (row == 2) {
        char cd[32];
        fmt_countdown(cd, sizeof cd);
        card_row(y, tr("Auto-stop", "Arr\xC3\xAAt auto"), cd, ink);
    } else {
        char b[48];
        snprintf(b, sizeof b, (ui_lang() == LANG_FR ? "%ld livre%s" : "%ld book%s"), lib_files, lib_files == 1 ? "" : "s");
        card_row(y, tr("Library", "Biblioth\xC3\xA8que"), b, ink);
    }
}

static void draw_state_text(void) {
    fill(0, STATE_Y - 10, W, CARD_Y - STATE_Y - 10, WHITE);
    text(&f_serif_bold, 62, MARGIN, STATE_Y - 10, on ? tr("Files over Wi-Fi is on", "Fichiers par Wi-Fi activ\xC3\xA9s") : tr("Files over Wi-Fi is off", "Fichiers par Wi-Fi d\xC3\xA9sactiv\xC3\xA9s"), BLACK);
    const char *sub = !on ? tr("Start it to upload files from a phone or computer.", "D\xC3\xA9marrez-le pour envoyer des fichiers depuis un t\xC3\xA9l\xC3\xA9phone ou un ordinateur.")
                    : url[0] ? tr("Open the address or scan the code on the same Wi-Fi.", "Ouvrez l'adresse ou scannez le code sur le m\xC3\xAAme Wi-Fi.")
                             : tr("Waiting for Wi-Fi. Join a network in the Wi-Fi app.", "En attente du Wi-Fi. Rejoignez un r\xC3\xA9seau dans l'app Wi-Fi.");
    char fit[180];
    text_fit(&f_ui, 31, sub, W - 2 * MARGIN, fit, sizeof fit);
    text(&f_ui, 31, MARGIN, STATE_Y + 82, fit, 0x40);
}

static void draw_qr(void) {
    int box = QR_MAX + 20;
    int bx = (W - box) / 2, by = QR_Y;
    fill(0, CARD_Y + CARD_H + 4, W, CAPTION_Y - CARD_Y - CARD_H - 4, WHITE);
    if (!on || !url[0]) {
        rrect_line(bx, by, box, box, 20, 3, 0xB0);
        char msg[120];
        snprintf(msg, sizeof msg, "%s", !on ? tr("Start the server to show a QR code", "D\xC3\xA9marrez le serveur pour afficher un QR code") : tr("QR code appears once Wi-Fi has an address", "Le QR code appara\xC3\xAEt d\xC3\xA8s que le Wi-Fi a une adresse"));
        char fit[160];
        text_fit(&f_ui, 32, msg, box - 70, fit, sizeof fit);
        text_center(&f_ui, 32, W / 2, by + box / 2 - 18, fit, 0x70);
        return;
    }
    static fs_qr q;
    if (qr_encode(url, &q)) {
        text_center(&f_ui, 32, W / 2, by + box / 2, tr("The address is too long for a QR code", "L'adresse est trop longue pour un QR code"), 0x70);
        return;
    }
    int total_mods = q.size + 8;
    int scale = QR_MAX / total_mods;
    if (scale < 3) scale = 3;
    int side = total_mods * scale;
    if (side > box - 8) {
        scale = (box - 8) / total_mods;
        if (scale < 2) scale = 2;
        side = total_mods * scale;
    }
    int qx = (W - side) / 2, qy = by + (box - side) / 2;
    fill(qx, qy, side, side, WHITE);
    for (int y = 0; y < q.size; y++)
        for (int x = 0; x < q.size; x++)
            if (q.module[y][x])
                fill(qx + (x + 4) * scale, qy + (y + 4) * scale, scale, scale, BLACK);
}

static void draw_controls(void) {
    fill(0, POWER_Y - 10, W, H - POWER_Y + 10, WHITE);
    power_btn = (rect){MARGIN, POWER_Y, W - 2 * MARGIN, 105};
    pill(power_btn, on ? tr("Stop", "Arr\xC3\xAAter") : tr("Start", "D\xC3\xA9marrer"), !on);

    int bw = (W - 2 * MARGIN - 40) / 2;
    change_btn = (rect){MARGIN, PINBTN_Y, bw, 95};
    toggle_btn = (rect){MARGIN + bw + 40, PINBTN_Y, bw, 95};
    pill(change_btn, pin_required ? tr("Change PIN", "Changer le PIN") : tr("Set PIN", "D\xC3\xA9" "finir le PIN"), 0);
    pill(toggle_btn, pin_required ? tr("PIN off", "PIN d\xC3\xA9sactiv\xC3\xA9") : tr("PIN on", "PIN activ\xC3\xA9"), 0);

    const char *hint = tr("The server stops after inactivity and when you leave this screen.", "Le serveur s'arr\xC3\xAAte apr\xC3\xA8s inactivit\xC3\xA9 et quand vous quittez cet \xC3\xA9" "cran.");
    char fit[180];
    text_fit(&f_ui, 26, hint, W - 2 * MARGIN, fit, sizeof fit);
    text_center(&f_ui, 26, W / 2, HINT_Y, fit, 0x60);
}

static void draw_caption(void) {
    fill(0, CAPTION_Y - 6, W, POWER_Y - 10 - (CAPTION_Y - 6), WHITE);
    if (on && url[0]) {
        char fit[160];
        text_fit(&f_ui, 28, tr("Scan with a phone camera, or type the address above", "Scannez avec l'appareil photo, ou saisissez l'adresse ci-dessus"), W - 2 * MARGIN, fit, sizeof fit);
        text_center(&f_ui, 28, W / 2, CAPTION_Y, fit, 0x60);
    }
}

static void draw_page(void) {
    on = running;
    header(tr("Files", "Fichiers"));
    draw_state_text();
    fill(MARGIN + 4, CARD_Y + 4, W - 2 * MARGIN - 8, CARD_H - 8, WHITE);
    rrect_line(MARGIN, CARD_Y, W - 2 * MARGIN, CARD_H, 24, 3, on ? BLACK : 0xA0);
    for (int r = 0; r < 4; r++) draw_card_row(r);
    draw_qr();
    draw_caption();
    draw_controls();
    flip();
    idle_hook = on ? 0 : sleep_now;
}

static void redraw_countdown(void) {
    if (!on) return;
    fill(MARGIN + 8, COUNT_Y - 10, W - 2 * MARGIN - 16, ROW_H - 2, WHITE);
    draw_card_row(2);
    refresh(MARGIN + 4, COUNT_Y - 12, W - 2 * MARGIN - 8, ROW_H, WF_GL16, 0, 0);
}

/* ---- actions -------------------------------------------------------------- */

static void message(const char *msg, int redraw) {
    toast(msg);
    sleep(2);
    if (redraw) {
        read_state();
        draw_page();
    }
}

static void stop_helper(void) {
    if (running) helper_run("stop", NULL, NULL, 0);
}

static void change_pin(void) {
    char buf[16] = "";
    if (!text_entry(tr("New PIN", "Nouveau PIN"), tr("Choose exactly 6 digits for the Files server", "Choisissez exactement 6 chiffres pour le serveur Fichiers"), buf, sizeof buf, 0)) {
        draw_page();
        return;
    }
    int valid = strlen(buf) == 6;
    for (const char *p = buf; *p; p++) if (!isdigit((unsigned char)*p)) valid = 0;
    if (!valid) {
        draw_page();
        message(tr("Use exactly 6 digits", "Utilisez exactement 6 chiffres"), 1);
        return;
    }
    int was = running;
    if (was) helper_run("stop", NULL, NULL, 0);
    helper_run("pin", buf, NULL, 0);
    if (was) helper_run("start", NULL, NULL, 0);
    read_state();
    draw_page();
    message(tr("PIN saved", "PIN enregistr\xC3\xA9"), 1);
}

static void toggle_pin(void) {
    int was = running;
    if (was) helper_run("stop", NULL, NULL, 0);
    helper_run("pin", pin_required ? "off" : "on", NULL, 0);
    if (was) helper_run("start", NULL, NULL, 0);
    read_state();
    draw_page();
    message(pin_required ? tr("PIN required", "PIN requis") : tr("PIN turned off", "PIN d\xC3\xA9sactiv\xC3\xA9"), 1);
}

int main(void) {
    if (fb_open() || fonts_load()) return 1;
    input_open();
    signal(SIGCHLD, SIG_DFL);
    read_state();
    draw_page();
    time_t last_tick = time(0);
    for (;;) {
        event e = input_wait(1000);
        if (e.type == EV_POWER) {
            stop_helper();
            return 0;
        }
        if (e.type == EV_NONE) {
            time_t now = time(0);
            if (now - last_tick < 1) continue;
            long elapsed = (long)(now - last_tick);
            last_tick = now;
            if (on && remaining > 0) {
                remaining = remaining > elapsed ? remaining - elapsed : 0;
                redraw_countdown();
            }
            /* Update from fileserver every 5 s, or at once when the local
             * countdown reaches zero so a stopped server is noticed. */
            if (now < next_poll && !(on && remaining == 0)) continue;
            int was_url = url[0] != 0;
            char old_url[128], old_pin[16];
            snprintf(old_url, sizeof old_url, "%s", url);
            snprintf(old_pin, sizeof old_pin, "%s", pin);
            int old_required = pin_required;
            long old_remaining = remaining, old_lib = lib_files;
            read_state();
            int major = (on != running) || (strcmp(old_url, url) != 0) || (strcmp(old_pin, pin) != 0) ||
                        (old_required != pin_required) || (old_lib != lib_files) || (was_url != (url[0] != 0));
            if (major) {
                draw_page();
            } else if (on && remaining != old_remaining) {
                redraw_countdown();
            }
            continue;
        }
        if (e.type == EV_DOWN) {
            if (hit(back_btn, e.x, e.y)) press_on(back_btn);
            else if (hit(power_btn, e.x, e.y)) press_on(power_btn);
            else if (hit(change_btn, e.x, e.y)) press_on(change_btn);
            else if (hit(toggle_btn, e.x, e.y)) press_on(toggle_btn);
            continue;
        }
        if (e.type != EV_TAP) continue;
        if (hit(back_btn, e.x, e.y)) {
            press_forget();
            stop_helper();
            return 0;
        }
        if (hit(power_btn, e.x, e.y)) {
            press_forget();
            if (running) {
                helper_run("stop", NULL, NULL, 0);
                read_state();
                draw_page();
            } else {
                toast(tr("Starting...", "D\xC3\xA9marrage..."));
                helper_run("start", NULL, NULL, 0);
                read_state();
                draw_page();
            }
            continue;
        }
        if (hit(change_btn, e.x, e.y)) {
            press_forget();
            change_pin();
            continue;
        }
        if (hit(toggle_btn, e.x, e.y)) {
            press_forget();
            toggle_pin();
            continue;
        }
        press_off();
    }
}
