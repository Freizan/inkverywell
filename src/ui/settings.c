/* settings: interface language (English / French), date, time zone, NTP clock
 * sync and manual clock setting, power controls (restart, power off, stock
 * Kindle UI), the passcode (lock.h), software updates (the update screen),
 * a 24-hour battery graph, and an About card. Exits 10, 11 or 12 to ask home
 * (and through it own-init) for the Kindle UI, a reboot or power off. */
#include "ui.h"
#include "lock.h"
#include <ctype.h>
#include <strings.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>

#ifndef BATTERY_LOG
#define BATTERY_LOG "/mnt/us/linux/battery.log"
#endif
#ifndef TZ_USER_FILE
#define TZ_USER_FILE "/mnt/us/linux/timezone"
#endif
#ifndef TZ_SYS_FILE
#define TZ_SYS_FILE "/etc/timezone"
#endif
#ifndef LOCALTIME_FILE
#define LOCALTIME_FILE "/etc/localtime"
#endif
#ifndef ZONEINFO_DIR
#define ZONEINFO_DIR "/usr/share/zoneinfo"
#endif
#ifndef ZONE_TAB
#define ZONE_TAB ZONEINFO_DIR "/zone1970.tab"
#endif
#define DAY (24 * 3600)

/* ---- time zones & system clock -------------------------------------------- */

#define MAX_ZONES 450
static char zones[MAX_ZONES][64];
static int nzones;

static int zone_cmp(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void load_zones(void) {
    if (nzones) return;
    snprintf(zones[nzones++], sizeof zones[0], "UTC");
    FILE *f = fopen(ZONE_TAB, "r");
    char line[512];
    while (f && fgets(line, sizeof line, f) && nzones < MAX_ZONES) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char *t1 = strchr(line, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : 0;
        if (!t2) continue;
        char *z = t2 + 1;
        z[strcspn(z, "\t\r\n")] = 0;
        if (!z[0] || !strcmp(z, "UTC")) continue;
        char path[128];
        snprintf(path, sizeof path, ZONEINFO_DIR "/%s", z);
        if (access(path, R_OK)) continue;
        int dup = 0;
        for (int i = 0; i < nzones; i++) if (!strcmp(zones[i], z)) { dup = 1; break; }
        if (!dup) snprintf(zones[nzones++], sizeof zones[0], "%s", z);
    }
    if (f) fclose(f);
    if (nzones > 1) qsort(zones + 1, nzones - 1, sizeof zones[0], zone_cmp);
}

static void current_zone(char *out, int n) {
    read_str(TZ_USER_FILE, out, n);
    if (!out[0]) read_str(TZ_SYS_FILE, out, n);
    if (!out[0]) snprintf(out, n, "UTC");
}

/* Copies src to dst atomically. */
static int copy_file(const char *src, const char *dst) {
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    FILE *out = save_begin(dst);
    if (!out) { close(in); return -1; }
    unsigned char buf[4096];
    ssize_t r;
    while ((r = read(in, buf, sizeof buf)) > 0)
        if (fwrite(buf, 1, (size_t)r, out) != (size_t)r) break;
    close(in);
    return r < 0 ? (save_end(out, dst, 0), -1) : save_end(out, dst, 0);
}

static int apply_timezone(const char *zone) {
    char zpath[128];
    if (!zone[0] || strstr(zone, "..") || zone[0] == '/') return -1;
    snprintf(zpath, sizeof zpath, ZONEINFO_DIR "/%s", zone);
    if (access(zpath, R_OK)) return -1;
    if (copy_file(zpath, LOCALTIME_FILE)) return -1;
    FILE *f1 = save_begin(TZ_SYS_FILE);
    if (f1) fprintf(f1, "%s\n", zone);
    save_end(f1, TZ_SYS_FILE, 0);
    FILE *f2 = save_begin(TZ_USER_FILE);
    if (f2) fprintf(f2, "%s\n", zone);
    int r = save_end(f2, TZ_USER_FILE, 1);
    setenv("TZ", zone, 1);
    tzset();
    return r;
}

static void format_utc_offset(const struct tm *tm, char *out, int n) {
    long off = tm->tm_gmtoff;
    char sign = off >= 0 ? '+' : '-';
    if (off < 0) off = -off;
    snprintf(out, n, "UTC%c%02ld:%02ld", sign, off / 3600, (off % 3600) / 60);
}

/* Preview local time and UTC offset in a candidate zone without changing /etc. */
static void preview_zone(const char *zone, time_t now, char *out, int n) {
    char cur[64];
    current_zone(cur, sizeof cur);
    setenv("TZ", zone, 1);
    tzset();
    struct tm *tm = localtime(&now);
    if (tm) {
        char off[24];
        format_utc_offset(tm, off, sizeof off);
        snprintf(out, n, "%02d:%02d (%s)", tm->tm_hour, tm->tm_min, off);
    } else out[0] = 0;
    setenv("TZ", cur, 1);
    tzset();
}

static int has_default_route(void) {
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return 0;
    char line[256], iface[32], dest[32];
    int ok = 0;
    if (fgets(line, sizeof line, f)) {
        while (fgets(line, sizeof line, f))
            if (sscanf(line, "%31s %31s", iface, dest) == 2 && !strcmp(dest, "00000000")) { ok = 1; break; }
    }
    fclose(f);
    return ok;
}

static int run_silent(char *const argv[]) {
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
        for (int fd = 3; fd < 256; fd++) close(fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid) return -1;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

static void save_hwclock(void) {
    char *argv[] = {"hwclock", "-w", "-u", 0};
    run_silent(argv);
}

static int sync_ntp(void) {
    char *argv[] = {"timeout", "15", "ntpd", "-n", "-q", "-p", "time.cloudflare.com", "-p", "pool.ntp.org", 0};
    if (run_silent(argv) != 0) return -1;
    save_hwclock();
    return 0;
}

/* ---- timezone picker sub-screens ------------------------------------------ */

static int substr_ci(const char *hay, const char *needle) {
    if (!*needle) return 1;
    size_t nl = strlen(needle);
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, nl)) return 1;
    return 0;
}

static void zone_city_label(const char *z, char *out, int n) {
    const char *slash = strchr(z, '/');
    snprintf(out, n, "%s", slash ? slash + 1 : z);
    for (char *p = out; *p; p++) if (*p == '_') *p = ' ';
}

/* Paged list of zone indices into zones[]; returns 1 if one was picked. */
static int pick_zone_list(const char *title, const int *idx, int n, int full_name) {
    const int list_y = 170, row_h = 112, per = (H - list_y - 150) / row_h;
    const rect prev_b = {MARGIN, H - 120, 230, 90}, next_b = {W - MARGIN - 230, H - 120, 230, 90};
    char cur[64];
    current_zone(cur, sizeof cur);
    int start = 0;
    for (int i = 0; i < n; i++) if (!strcmp(zones[idx[i]], cur)) { start = (i / per) * per; break; }
    int top = start;
    for (;;) {
        time_t now = time(0);
        header(title);
        if (!n) text(&f_ui, 36, MARGIN, list_y + 40, tr("No matching time zone.", "Aucun fuseau correspondant."), 0x50);
        for (int i = top; i < n && i < top + per; i++) {
            const char *z = zones[idx[i]];
            int active = !strcmp(z, cur);
            int y = list_y + (i - top) * row_h;
            char lab[96], fit[96], sub[48];
            if (full_name) {
                snprintf(lab, sizeof lab, "%s", z);
                for (char *p = lab; *p; p++) if (*p == '_') *p = ' ';
            } else zone_city_label(z, lab, sizeof lab);
            preview_zone(z, now, sub, sizeof sub);
            int subw = text_width(&f_ui, 28, sub) + 30;
            text_fit(active ? &f_ui_bold : &f_ui, 38, lab, W - 2 * MARGIN - subw, fit, sizeof fit);
            text(active ? &f_ui_bold : &f_ui, 38, MARGIN, y + 32, fit, BLACK);
            text_right(active ? &f_ui_bold : &f_ui, 28, W - MARGIN, y + 40, sub, active ? BLACK : 0x60);
            fill(MARGIN, y + row_h - 2, W - 2 * MARGIN, 1, 0xB0);
        }
        if (top > 0) pill(prev_b, tr("Previous", "Pr\xC3\xA9" "c\xC3\xA9" "dent"), 0);
        if (top + per < n) pill(next_b, tr("Next", "Suivant"), 0);
        if (n > per) {
            char pgs[32];
            snprintf(pgs, sizeof pgs, "%d / %d", top / per + 1, (n + per - 1) / per);
            text_center(&f_ui, 30, W / 2, H - 92, pgs, 0x50);
        }
        flip();
        for (;;) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); break; }
            if (e.type == EV_DOWN) {
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                else if (top > 0 && hit(prev_b, e.x, e.y)) press_on(prev_b);
                else if (top + per < n && hit(next_b, e.x, e.y)) press_on(next_b);
                else if (e.y >= list_y && e.y < list_y + per * row_h) {
                    int i = top + (e.y - list_y) / row_h;
                    if (i < n) press_on((rect){0, list_y + (i - top) * row_h, W, row_h - 2});
                }
                continue;
            }
            if (e.type != EV_TAP) continue;
            press_forget();
            if (hit(back_btn, e.x, e.y)) return 0;
            if (top > 0 && hit(prev_b, e.x, e.y)) { top -= per; break; }
            if (top + per < n && hit(next_b, e.x, e.y)) { top += per; break; }
            if (e.y >= list_y && e.y < list_y + per * row_h) {
                int i = top + (e.y - list_y) / row_h;
                if (i < n) {
                    if (apply_timezone(zones[idx[i]]) == 0) {
                        toast(tr("Time zone updated", "Fuseau horaire enregistr\xC3\xA9"));
                        usleep(900000);
                        return 1;
                    }
                    toast(tr("Couldn't set time zone", "Impossible d'appliquer ce fuseau"));
                    sleep(2);
                    break;
                }
            }
            press_off();
        }
    }
}

static void pick_timezone(void) {
    static const struct { const char *prefix, *en, *fr; } regions[] = {
        {"UTC", "UTC (Universal Time)", "UTC (Temps universel)"},
        {"Europe/", "Europe", "Europe"},
        {"America/", "Americas", "Am\xC3\xA9riques"},
        {"Africa/", "Africa", "Afrique"},
        {"Asia/", "Asia", "Asie"},
        {"Atlantic/", "Atlantic", "Atlantique"},
        {"Australia/", "Australia", "Australie"},
        {"Indian/", "Indian Ocean", "Oc\xC3\xA9" "an Indien"},
        {"Pacific/", "Pacific", "Pacifique"},
        {"Antarctica/", "Antarctica", "Antarctique"},
    };
    const int nreg = (int)(sizeof regions / sizeof *regions);
    const int list_y = 300, row_h = 108;
    load_zones();
    for (;;) {
        char cur[64];
        current_zone(cur, sizeof cur);
        header(tr("Time zone", "Fuseau horaire"));
        rect search_b = {MARGIN, 174, W - 2 * MARGIN, 96};
        pill(search_b, tr("Search a city...", "Rechercher une ville..."), 0);
        for (int i = 0; i < nreg; i++) {
            int y = list_y + i * row_h;
            int active = !strcmp(regions[i].prefix, "UTC") ? !strcmp(cur, "UTC")
                                                           : !strncmp(cur, regions[i].prefix, strlen(regions[i].prefix));
            const char *lab = tr(regions[i].en, regions[i].fr);
            text(active ? &f_ui_bold : &f_ui, 38, MARGIN, y + 30, lab, BLACK);
            if (active) text_right(&f_ui_bold, 28, W - MARGIN, y + 38, cur, 0x50);
            else text_right(&f_ui, 34, W - MARGIN, y + 32, ">", 0x60);
            fill(MARGIN, y + row_h - 2, W - 2 * MARGIN, 1, 0xB0);
        }
        flip();
        for (;;) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); break; }
            if (e.type == EV_DOWN) {
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                else if (hit(search_b, e.x, e.y)) press_on(search_b);
                else if (e.y >= list_y && e.y < list_y + nreg * row_h) {
                    int i = (e.y - list_y) / row_h;
                    press_on((rect){0, list_y + i * row_h, W, row_h - 2});
                }
                continue;
            }
            if (e.type != EV_TAP) continue;
            press_forget();
            if (hit(back_btn, e.x, e.y)) return;
            if (hit(search_b, e.x, e.y)) {
                char q[64] = "";
                kb_enter_label = tr("Search", "Chercher");
                int ok = text_entry(tr("Time zone", "Fuseau horaire"),
                                    tr("City or region (e.g. Paris, Montreal, Tokyo)", "Ville ou r\xC3\xA9gion (ex. Paris, Montreal, Tokyo)"),
                                    q, sizeof q, 0);
                kb_enter_label = 0;
                if (!ok) break;
                for (char *p = q; *p; p++) if (*p == ' ') *p = '_';
                int idx[MAX_ZONES], n = 0;
                for (int i = 0; i < nzones; i++) if (substr_ci(zones[i], q)) idx[n++] = i;
                if (pick_zone_list(tr("Time zone", "Fuseau horaire"), idx, n, 1)) return;
                break;
            }
            if (e.y >= list_y && e.y < list_y + nreg * row_h) {
                int r = (e.y - list_y) / row_h;
                if (r == 0) {
                    if (apply_timezone("UTC") == 0) {
                        toast(tr("Time zone updated", "Fuseau horaire enregistr\xC3\xA9"));
                        usleep(900000);
                        return;
                    }
                    break;
                }
                int idx[MAX_ZONES], n = 0;
                size_t pl = strlen(regions[r].prefix);
                for (int i = 0; i < nzones; i++)
                    if (!strncmp(zones[i], regions[r].prefix, pl)) idx[n++] = i;
                if (pick_zone_list(tr(regions[r].en, regions[r].fr), idx, n, 0)) return;
                break;
            }
            press_off();
        }
    }
}

/* ---- manual date & time sub-screen ---------------------------------------- */

static int days_in_month(int year, int mon) {
    static const int md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (mon == 2) {
        int leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        return 28 + leap;
    }
    return (mon >= 1 && mon <= 12) ? md[mon - 1] : 31;
}

static void manual_time_screen(void) {
    time_t now = time(0);
    struct tm cur = *localtime(&now);
    int vals[5] = {cur.tm_year + 1900, cur.tm_mon + 1, cur.tm_mday, cur.tm_hour, cur.tm_min};
    if (vals[0] < 2024) vals[0] = 2026;
    const int list_y = 220, row_h = 144;
    rect less[5], more[5], apply_b = {MARGIN, H - 180, W - 2 * MARGIN, 112};
    for (int i = 0; i < 5; i++) {
        int y = list_y + i * row_h;
        less[i] = (rect){W - MARGIN - 240, y + 22, 104, 96};
        more[i] = (rect){W - MARGIN - 104, y + 22, 104, 96};
    }
    int dirty_row = -1;
    for (;;) {
        const char *labels[5] = {
            tr("Year", "Ann\xC3\xA9" "e"),
            tr("Month", "Mois"),
            tr("Day", "Jour"),
            tr("Hour", "Heure"),
            tr("Minute", "Minute"),
        };
        if (dirty_row < 0) header(tr("Set date & time", "R\xC3\xA9gler date et heure"));
        for (int i = 0; i < 5; i++) {
            if (dirty_row >= 0 && dirty_row != i) continue;
            int y = list_y + i * row_h;
            fill(0, y, W, row_h, WHITE);
            text(&f_ui_bold, 38, MARGIN, y + 46, labels[i], BLACK);
            char v[64];
            if (i == 1) snprintf(v, sizeof v, "%02d (%s)", vals[1], fmt_short_month(vals[1] - 1));
            else if (i >= 2) snprintf(v, sizeof v, "%02d", vals[i]);
            else snprintf(v, sizeof v, "%d", vals[i]);
            text_right(&f_ui_bold, 42, W - MARGIN - 276, y + 44, v, BLACK);
            pill(less[i], "\xE2\x88\x92", 0);
            pill(more[i], "+", 0);
            fill(MARGIN, y + row_h - 2, W - 2 * MARGIN, 1, 0xB0);
        }
        if (dirty_row < 0) {
            char z[64], hint[128];
            current_zone(z, sizeof z);
            snprintf(hint, sizeof hint, "%s : %s", tr("Local time zone", "Fuseau actif"), z);
            text_center(&f_ui, 28, W / 2, H - 246, hint, 0x60);
            pill(apply_b, tr("Apply", "Appliquer"), 1);
            flip();
        } else {
            refresh(0, list_y + dirty_row * row_h, W, row_h, WF_GC16, 0, 0);
        }
        dirty_row = -1;
        while (dirty_row < 0) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); break; }
            if (e.type == EV_DOWN) {
                if (hit(back_btn, e.x, e.y)) press_on(back_btn);
                else if (hit(apply_b, e.x, e.y)) press_on(apply_b);
                else for (int i = 0; i < 5; i++) {
                    if (hit(less[i], e.x, e.y)) press_on(less[i]);
                    else if (hit(more[i], e.x, e.y)) press_on(more[i]);
                }
                continue;
            }
            if (e.type != EV_TAP) continue;
            press_forget();
            if (hit(back_btn, e.x, e.y)) return;
            if (hit(apply_b, e.x, e.y)) {
                struct tm t = {0};
                t.tm_year = vals[0] - 1900;
                t.tm_mon = vals[1] - 1;
                t.tm_mday = vals[2];
                t.tm_hour = vals[3];
                t.tm_min = vals[4];
                t.tm_isdst = -1;
                time_t epoch = mktime(&t);
                struct timespec ts = {epoch, 0};
                if (epoch != (time_t)-1 && clock_settime(CLOCK_REALTIME, &ts) == 0) {
                    save_hwclock();
                    toast(tr("Clock updated", "Heure enregistr\xC3\xA9" "e"));
                    usleep(900000);
                    return;
                }
                toast(tr("Couldn't set system clock", "Impossible de r\xC3\xA9gler l'horloge"));
                sleep(2);
                break;
            }
            for (int i = 0; i < 5; i++) {
                int step = hit(less[i], e.x, e.y) ? -1 : hit(more[i], e.x, e.y) ? 1 : 0;
                if (!step) continue;
                if (i == 0) { vals[0] += step; if (vals[0] < 2020) vals[0] = 2020; if (vals[0] > 2099) vals[0] = 2099; }
                else if (i == 1) vals[1] = (vals[1] - 1 + step + 12) % 12 + 1;
                else if (i == 2) { int md = days_in_month(vals[0], vals[1]); vals[2] = (vals[2] - 1 + step + md) % md + 1; }
                else if (i == 3) vals[3] = (vals[3] + step + 24) % 24;
                else if (i == 4) vals[4] = (vals[4] + step + 60) % 60;
                int md = days_in_month(vals[0], vals[1]);
                if (vals[2] > md) {
                    vals[2] = md;
                    dirty_row = -1; /* redraw day row too */
                    goto redraw_all;
                }
                dirty_row = i;
            }
            if (dirty_row < 0) press_off();
        }
        continue;
redraw_all:;
    }
}

/* ---- main settings screens (2 tabs) --------------------------------------- */

enum { TAB_GENERAL = 0, TAB_SYSTEM = 1 };
static int cur_tab = TAB_GENERAL;

static rect tab_gen_btn, tab_sys_btn;
static rect lang_en_btn, lang_fr_btn;
static rect tz_btn, sync_btn, manual_btn;
static rect restart_btn, off_btn, kindle_btn, passcode_btn, update_btn;

static void about_row(int *y, const char *k, const char *v) {
    char fit[120];
    text(&f_ui, 30, MARGIN + 30, *y, k, 0x60);
    text_fit(&f_ui_bold, 30, v, W - 2 * MARGIN - 360, fit, sizeof fit);
    text_right(&f_ui_bold, 30, W - MARGIN - 30, *y, fit, BLACK);
    *y += 50;
}

/* The battery over the last 24 hours, with charging shaded. */
static void battery_graph(int x, int y, int w, int h) {
    static long t[2000];
    static int pct[2000], chg[2000];
    int n = 0;
    long now = (long)time(0);
    char st[32];
    FILE *f = fopen(BATTERY_LOG, "r");
    while (f && n < 2000 && fscanf(f, "%ld %d %31s", &t[n], &pct[n], st) == 3) {
        chg[n] = !strcmp(st, "Charging") || !strcmp(st, "Full");
        if (t[n] > now - DAY && t[n] <= now) n++;
    }
    if (f) fclose(f);
    rrect_line(x, y, w, h, 18, 3, BLACK);
    int gx = x + 70, gw = w - 100, gy = y + 24, gh = h - 74;
    for (int k = 0; k <= 4; k++) {
        int yy = gy + gh - gh * k / 4;
        fill(gx, yy, gw, 1, k == 0 ? 0x60 : 0xC8);
        if (k % 2 == 0) {
            char l[8];
            snprintf(l, sizeof l, "%d", k * 25);
            text_right(&f_ui, 22, gx - 10, yy - 13, l, 0x60);
        }
    }
    const char *ticks[5] = {
        tr("24h ago", "-24h"), "18h", "12h", "6h", tr("now", "maint.")
    };
    for (int k = 0; k <= 4; k++) {
        int xx = gx + gw * k / 4;
        fill(xx, gy + gh, 1, 8, 0x60);
        int tw = text_width(&f_ui, 22, ticks[k]);
        text(&f_ui, 22, k == 0 ? xx : k == 4 ? xx - tw : xx - tw / 2, gy + gh + 12, ticks[k], 0x60);
    }
    if (n < 2) {
        const char *msg = tr("The graph fills in over the next few hours.", "Le graphique se remplira au fil des heures.");
        int mw = text_width(&f_ui, 28, msg);
        fill(gx + gw / 2 - mw / 2 - 16, gy + gh / 2 - 26, mw + 32, 56, WHITE);
        text_center(&f_ui, 28, gx + gw / 2, gy + gh / 2 - 16, msg, 0x60);
        return;
    }
    for (int i = 1; i < n; i++) {
        float x0 = gx + gw * (float)(t[i - 1] - (now - DAY)) / DAY, x1 = gx + gw * (float)(t[i] - (now - DAY)) / DAY;
        float y0 = gy + gh - gh * pct[i - 1] / 100.0f, y1 = gy + gh - gh * pct[i] / 100.0f;
        if (t[i] - t[i - 1] > 1800) continue; /* the Kindle was off or asleep: leave a gap */
        if (chg[i]) fill((int)x0, (int)fminf(y0, y1), (int)(x1 - x0) + 1, gy + gh - (int)fminf(y0, y1), 0xD8);
        line(x0, y0, x1, y1, 4, BLACK);
    }
}

static void draw_tabs(void) {
    int bw = (W - 2 * MARGIN - 28) / 2;
    tab_gen_btn = (rect){MARGIN, 178, bw, 86};
    tab_sys_btn = (rect){MARGIN + bw + 28, 178, bw, 86};
    pill(tab_gen_btn, tr("General", "G\xC3\xA9n\xC3\xA9ral"), cur_tab == TAB_GENERAL);
    pill(tab_sys_btn, tr("Battery & About", "Batterie & Infos"), cur_tab == TAB_SYSTEM);
}

static void draw_general(void) {
    int bw = (W - 2 * MARGIN - 32) / 2;

    /* Language */
    text(&f_ui_bold, 40, MARGIN, 302, tr("Language", "Langue de l'interface"), BLACK);
    lang_en_btn = (rect){MARGIN, 366, bw, 98};
    lang_fr_btn = (rect){MARGIN + bw + 32, 366, bw, 98};
    pill(lang_en_btn, "English", ui_lang() == LANG_EN);
    pill(lang_fr_btn, "Fran\xC3\xA7" "ais", ui_lang() == LANG_FR);

    /* Date & Time */
    text(&f_ui_bold, 40, MARGIN, 506, tr("Date & time", "Date et heure"), BLACK);
    int cy = 570, ch = 356;
    rrect_line(MARGIN, cy, W - 2 * MARGIN, ch, 24, 3, BLACK);

    time_t now = time(0);
    struct tm *tm = localtime(&now);
    char hm[16] = "--:--", dstr[80] = "", zone[64], off[24] = "", zline[96], fit[120];
    if (tm) {
        strftime(hm, sizeof hm, "%H:%M", tm);
        fmt_date_year(tm, dstr, sizeof dstr);
        format_utc_offset(tm, off, sizeof off);
    }
    current_zone(zone, sizeof zone);
    snprintf(zline, sizeof zline, "%s (%s)", zone, off);

    text(&f_ui, 30, MARGIN + 32, cy + 28, tr("Local time", "Heure locale"), 0x60);
    char dt_disp[120];
    snprintf(dt_disp, sizeof dt_disp, "%s  \xC2\xB7  %s", hm, dstr);
    text_fit(&f_ui_bold, 32, dt_disp, W - 2 * MARGIN - 310, fit, sizeof fit);
    text_right(&f_ui_bold, 32, W - MARGIN - 32, cy + 26, fit, BLACK);

    text(&f_ui, 30, MARGIN + 32, cy + 84, tr("Time zone", "Fuseau horaire"), 0x60);
    text_fit(&f_ui_bold, 32, zline, W - 2 * MARGIN - 310, fit, sizeof fit);
    text_right(&f_ui_bold, 32, W - MARGIN - 32, cy + 82, fit, BLACK);

    fill(MARGIN + 32, cy + 144, W - 2 * MARGIN - 64, 1, 0xC0);

    int cpad = 28, gap = 20;
    int cw2 = (W - 2 * MARGIN - 2 * cpad - gap) / 2;
    tz_btn = (rect){MARGIN + cpad, cy + 162, W - 2 * MARGIN - 2 * cpad, 80};
    sync_btn = (rect){MARGIN + cpad, cy + 256, cw2, 80};
    manual_btn = (rect){MARGIN + cpad + cw2 + gap, cy + 256, cw2, 80};
    pill(tz_btn, tr("Change time zone", "Changer de fuseau horaire"), 0);
    pill(sync_btn, tr("Sync clock (NTP)", "Synchroniser l'heure"), 0);
    pill(manual_btn, tr("Set manually", "R\xC3\xA9gler l'heure"), 0);

    /* Power / System */
    text(&f_ui_bold, 40, MARGIN, 968, tr("Power", "Alimentation"), BLACK);
    char hash[160];
    restart_btn = (rect){MARGIN, 1024, bw, 96};
    off_btn = (rect){MARGIN + bw + 32, 1024, bw, 96};
    kindle_btn = (rect){MARGIN, 1134, W - 2 * MARGIN, 96};
    passcode_btn = (rect){MARGIN, 1244, bw, 96};
    update_btn = (rect){MARGIN + bw + 32, 1244, bw, 96};
    pill(restart_btn, tr("Restart", "Red\xC3\xA9marrer"), 0);
    pill(off_btn, tr("Power off", "\xC3\x89teindre"), 0);
    pill(kindle_btn, tr("Open the stock Kindle UI once", "Ouvrir l'interface Kindle d'origine"), 0);
    pill(passcode_btn, passcode_load(hash, sizeof hash)
                           ? tr("Passcode: on", "Code : activ\xC3\xA9")
                           : tr("Passcode: off", "Code : d\xC3\xA9sactiv\xC3\xA9"), 0);
    pill(update_btn, tr("Software update", "Mise \xC3\xA0 jour"), 0);
}

static void draw_system(void) {
    char buf[160], a[64], b[64];
    text(&f_ui_bold, 40, MARGIN, 302, tr("Battery (last 24h)", "Batterie (24 derni\xC3\xA8res heures)"), BLACK);
    battery_graph(MARGIN, 366, W - 2 * MARGIN, 270);

    int y = 672;
    text(&f_ui_bold, 40, MARGIN, y, tr("About this Kindle", "\xC3\x80 propos de ce Kindle"), BLACK);
    y += 74;
    rrect_line(MARGIN, y - 20, W - 2 * MARGIN, 50 * 8 + 24, 24, 3, BLACK);
    struct utsname u;
    uname(&u);
    read_str("/etc/alpine-release", a, sizeof a);
    snprintf(buf, sizeof buf, "Inkwell \xC2\xB7 Alpine %s", a);
    about_row(&y, tr("System", "Syst\xC3\xA8me"), buf);
    about_row(&y, tr("Kernel", "Noyau"), u.release);
    struct sysinfo si;
    sysinfo(&si);
    snprintf(buf, sizeof buf, (ui_lang() == LANG_FR ? "%lu sur %lu Mo utilis\xC3\xA9s" : "%lu of %lu MB used"),
             (si.totalram - si.freeram - si.bufferram) * si.mem_unit >> 20, si.totalram * si.mem_unit >> 20);
    about_row(&y, tr("Memory", "M\xC3\xA9moire"), buf);
    struct statvfs vs;
    if (statvfs("/mnt/us", &vs) == 0) {
        snprintf(buf, sizeof buf, (ui_lang() == LANG_FR ? "%llu Mo libres" : "%llu MB free"), (unsigned long long)vs.f_bavail * vs.f_frsize >> 20);
        about_row(&y, tr("Storage", "Stockage"), buf);
    }
    snprintf(buf, sizeof buf, "%ldh %02ldm", si.uptime / 3600, si.uptime / 60 % 60);
    about_row(&y, tr("Up for", "Actif depuis"), buf);
    read_str(BATTERY_FILE("capacity"), a, sizeof a);
    battery_status(b, sizeof b);
    snprintf(buf, sizeof buf, "%s%%, %s", a, tr_battery_status(b));
    about_row(&y, tr("Battery", "Batterie"), buf);
    battery_cycles(a, sizeof a);
    snprintf(buf, sizeof buf, "%s cycles", a[0] ? a : "?");
    about_row(&y, tr("Battery age", "Cycles batterie"), buf);
    read_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", a, sizeof a);
    snprintf(buf, sizeof buf, "%s, %s", board_cpu(), a);
    about_row(&y, tr("Processor", "Processeur"), buf);
}

static void draw(void) {
    header(tr("Settings", "R\xC3\xA9glages"));
    draw_tabs();
    if (cur_tab == TAB_GENERAL) draw_general();
    else draw_system();
    text_center(&f_ui, 28, W / 2, H - 64,
                tr("everything on this screen is yours", "tout sur cet \xC3\xA9" "cran vous appartient"), 0x60);
    flip();
}

/* The update screen, which exits 11 to restart into an update. */
static int run_update(void) {
    int st = 0;
    wait_last_update();
    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/local/bin/update", "update", (char *)0);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, &st, 0);
    input_drain();
    screen_taken_back();
    return WIFEXITED(st) ? WEXITSTATUS(st) : 0;
}

/* Asks for the current passcode, if one is set. 1 when it was typed right. */
static int passcode_confirm(void) {
    char hash[160], code[PASSCODE_MAX + 1];
    if (!passcode_load(hash, sizeof hash)) return 1;
    const char *msg = tr("Enter the current passcode", "Saisissez le code d'acc\xC3\xA8s actuel");
    for (;;) {
        if (keypad(tr("Passcode", "Code d'acc\xC3\xA8s"), msg, code, 1, 0) != 1) return 0;
        if (passcode_matches(code, hash)) return 1;
        msg = tr("Wrong passcode, try again", "Code incorrect, r\xC3\xA9" "essayez");
    }
}

/* Asks for a new passcode twice and saves it. Returns what to tell the
 * owner, or 0 when they went back. */
static const char *passcode_set(void) {
    char code[PASSCODE_MAX + 1], again[PASSCODE_MAX + 1];
    const char *msg = tr("Choose 4 to 8 digits", "Choisissez 4 \xC3\xA0 8 chiffres");
    if (!passcode_confirm()) return 0;
    for (;;) {
        if (keypad(tr("Passcode", "Code d'acc\xC3\xA8s"), msg, code, 1, 0) != 1) return 0;
        if (!passcode_valid(code)) { msg = tr("Use 4 to 8 digits", "Utilisez 4 \xC3\xA0 8 chiffres"); continue; }
        if (keypad(tr("Passcode", "Code d'acc\xC3\xA8s"), tr("Enter it again", "Saisissez-le \xC3\xA0 nouveau"),
                   again, 1, 0) != 1) return 0;
        if (!strcmp(code, again)) break;
        msg = tr("They differ, choose again", "Ils diff\xC3\xA8rent, recommencez");
    }
    return passcode_save(code) ? tr("Couldn't save the passcode", "Impossible d'enregistrer le code")
                              : tr("Passcode on", "Code d'acc\xC3\xA8s activ\xC3\xA9");
}

static const char *passcode_turn_off(void) {
    if (!passcode_confirm()) return 0;
    return passcode_clear() ? tr("Couldn't remove the passcode", "Impossible de supprimer le code")
                            : tr("Passcode off", "Code d'acc\xC3\xA8s d\xC3\xA9sactiv\xC3\xA9");
}

/* ---- the passcode page ---------------------------------------------------- */

static const int grace_choices[4] = {0, 1, 5, 15};
static const char *grace_label(int i) {
    static const char *const en[4] = {"Never", "1 min", "5 min", "15 min"};
    static const char *const fr[4] = {"Jamais", "1 min", "5 min", "15 min"};
    return (ui_lang() == LANG_FR ? fr : en)[i];
}
static rect set_btn, clear_btn, grace_btns[4];

static void passcode_draw(void) {
    char hash[160];
    int on = passcode_load(hash, sizeof hash), bw = (W - 2 * MARGIN - 40) / 2;
    header(tr("Passcode", "Code d'acc\xC3\xA8s"));
    text(&f_ui, 34, MARGIN, 200,
         on ? tr("Asked at boot and when the Kindle wakes.", "Demand\xC3\xA9 au d\xC3\xA9marrage et au r\xC3\xA9veil.")
            : tr("Off. A passcode locks Inkwell at boot", "D\xC3\xA9sactiv\xC3\xA9. Un code verrouille Inkwell au d\xC3\xA9marrage"), 0x40);
    text(&f_ui, 34, MARGIN, 250,
         on ? tr("Your files stay readable over USB and SSH.", "Vos fichiers restent lisibles en USB et SSH.")
            : tr("and when the Kindle wakes.", "et au r\xC3\xA9veil du Kindle."), 0x40);
    set_btn = (rect){MARGIN, 330, on ? bw : W - 2 * MARGIN, 110};
    clear_btn = on ? (rect){MARGIN + bw + 40, 330, bw, 110} : (rect){0, 0, 0, 0};
    pill(set_btn, on ? tr("Change passcode", "Changer le code") : tr("Set a passcode", "D\xC3\xA9" "finir un code"), 0);
    if (on) pill(clear_btn, tr("Turn off passcode", "D\xC3\xA9sactiver le code"), 0);
    text(&f_ui_bold, 40, MARGIN, 500,
         tr("Skip it after a short sleep", "Ne pas le demander apr\xC3\xA8s un court sommeil"), BLACK);
    text(&f_ui, 30, MARGIN, 580,
         tr("Up to this long asleep, waking needs no passcode.", "Jusqu'\xC3\xA0 cette dur\xC3\xA9" "e de veille, aucun code au r\xC3\xA9veil."), 0x40);
    text(&f_ui, 30, MARGIN, 625,
         tr("It is always asked at boot and after a wrong one.", "Il est toujours demand\xC3\xA9 au d\xC3\xA9marrage et apr\xC3\xA8s une erreur."), 0x40);
    int gw = (W - 2 * MARGIN - 3 * 24) / 4, grace = grace_load();
    for (int i = 0; i < 4; i++) {
        grace_btns[i] = (rect){MARGIN + i * (gw + 24), 700, gw, 100};
        pill(grace_btns[i], grace_label(i), grace_choices[i] == grace);
    }
    flip();
}

/* Sets, changes and turns off the passcode, and sets the grace. */
static void passcode_page(void) {
    passcode_draw();
    for (;;) {
        event e = input_wait(-1);
        if (e.type == EV_POWER) { sleep_now(); continue; }
        if (e.type == EV_DOWN) {
            if (hit(back_btn, e.x, e.y)) press_on(back_btn);
            else if (hit(set_btn, e.x, e.y)) press_on(set_btn);
            else if (hit(clear_btn, e.x, e.y)) press_on(clear_btn);
            else for (int i = 0; i < 4; i++) if (hit(grace_btns[i], e.x, e.y)) press_on(grace_btns[i]);
            continue;
        }
        if (e.type != EV_TAP) continue;
        press_forget();
        if (hit(back_btn, e.x, e.y)) return;
        const char *done = 0;
        if (hit(set_btn, e.x, e.y)) done = passcode_set();
        else if (hit(clear_btn, e.x, e.y)) done = passcode_turn_off();
        else {
            for (int i = 0; i < 4; i++)
                if (hit(grace_btns[i], e.x, e.y) && grace_save(grace_choices[i]))
                    done = tr("Couldn't save the setting", "Impossible d'enregistrer ce r\xC3\xA9glage");
        }
        screen_taken_back();
        passcode_draw();
        if (done) { toast(done); sleep(2); passcode_draw(); }
    }
}

int main(void) {
    if (fb_open() || fonts_load()) return 1;
    input_open();
    char z[64];
    current_zone(z, sizeof z);
    setenv("TZ", z, 1);
    tzset();
    draw();
    long last_min = time(0) / 60;
    for (;;) {
        time_t now = time(0);
        event e = input_wait((int)(60 - now % 60) * 1000);
        if (e.type == EV_NONE) {
            long m = time(0) / 60;
            if (m != last_min) {
                last_min = m;
                if (cur_tab == TAB_GENERAL) draw();
            }
            continue;
        }
        if (e.type == EV_POWER) return 0;
        if (e.type == EV_DOWN) {
            if (hit(back_btn, e.x, e.y)) press_on(back_btn);
            else if (hit(tab_gen_btn, e.x, e.y)) press_on(tab_gen_btn);
            else if (hit(tab_sys_btn, e.x, e.y)) press_on(tab_sys_btn);
            else if (cur_tab == TAB_GENERAL) {
                if (hit(lang_en_btn, e.x, e.y)) press_on(lang_en_btn);
                else if (hit(lang_fr_btn, e.x, e.y)) press_on(lang_fr_btn);
                else if (hit(tz_btn, e.x, e.y)) press_on(tz_btn);
                else if (hit(sync_btn, e.x, e.y)) press_on(sync_btn);
                else if (hit(manual_btn, e.x, e.y)) press_on(manual_btn);
                else if (hit(restart_btn, e.x, e.y)) press_on(restart_btn);
                else if (hit(off_btn, e.x, e.y)) press_on(off_btn);
                else if (hit(kindle_btn, e.x, e.y)) press_on(kindle_btn);
                else if (hit(passcode_btn, e.x, e.y)) press_on(passcode_btn);
                else if (hit(update_btn, e.x, e.y)) press_on(update_btn);
            }
            continue;
        }
        if (e.type != EV_TAP) continue;
        press_forget();
        if (hit(back_btn, e.x, e.y)) return 0;
        if (hit(tab_gen_btn, e.x, e.y) && cur_tab != TAB_GENERAL) { cur_tab = TAB_GENERAL; draw(); continue; }
        if (hit(tab_sys_btn, e.x, e.y) && cur_tab != TAB_SYSTEM) { cur_tab = TAB_SYSTEM; draw(); continue; }
        if (cur_tab == TAB_GENERAL) {
            if (hit(lang_en_btn, e.x, e.y) && ui_lang() != LANG_EN) { lang_save(LANG_EN); draw(); continue; }
            if (hit(lang_fr_btn, e.x, e.y) && ui_lang() != LANG_FR) { lang_save(LANG_FR); draw(); continue; }
            if (hit(tz_btn, e.x, e.y)) { pick_timezone(); last_min = time(0) / 60; draw(); continue; }
            if (hit(sync_btn, e.x, e.y)) {
                if (!has_default_route()) {
                    toast(tr("No Wi-Fi connection", "Pas de connexion Wi-Fi"));
                    sleep(2);
                } else {
                    toast(tr("Syncing clock...", "Synchronisation de l'heure..."));
                    int ok = sync_ntp() == 0;
                    toast(ok ? tr("Clock synced", "Heure synchronis\xC3\xA9" "e")
                             : tr("Clock sync failed", "\xC3\x89" "chec de la synchronisation"));
                    sleep(2);
                }
                last_min = time(0) / 60;
                draw();
                continue;
            }
            if (hit(manual_btn, e.x, e.y)) { manual_time_screen(); last_min = time(0) / 60; draw(); continue; }
            if (hit(restart_btn, e.x, e.y)) return 11;
            if (hit(off_btn, e.x, e.y)) return 12;
            if (hit(kindle_btn, e.x, e.y)) return 10;
            if (hit(update_btn, e.x, e.y)) {
                if (run_update() == 11) return 11;
                draw();
                continue;
            }
            if (hit(passcode_btn, e.x, e.y)) {
                press_forget();
                passcode_page();
                screen_taken_back();
                draw();
                continue;
            }
        }
        press_off();
    }
}
