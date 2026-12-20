/* i18n.h: interface language (English and French) and localised date
 * formatting, without external locale tables (musl's static C locale only
 * carries English month and weekday names). Persisted in /mnt/us/linux/lang
 * and mirrored in /etc/own/lang so boot/shutdown screens read it too. */
#ifndef I18N_H
#define I18N_H
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef LANG_USER_FILE
#define LANG_USER_FILE "/mnt/us/linux/lang"
#endif
#ifndef LANG_SYS_FILE
#define LANG_SYS_FILE "/etc/own/lang"
#endif

enum { LANG_EN = 0, LANG_FR = 1, LANG_COUNT };

static int cur_lang = -1;

static int lang_parse(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    if ((s[0] == 'f' || s[0] == 'F') && (s[1] == 'r' || s[1] == 'R')) return LANG_FR;
    return LANG_EN;
}

static const char *lang_code(int lang) { return lang == LANG_FR ? "fr" : "en"; }

static void lang_reload(void) {
    char buf[16] = "";
    FILE *f = fopen(LANG_USER_FILE, "r");
    if (!f) f = fopen(LANG_SYS_FILE, "r");
    if (f) {
        if (!fgets(buf, sizeof buf, f)) buf[0] = 0;
        fclose(f);
    }
    cur_lang = lang_parse(buf);
}

static int ui_lang(void) {
    if (cur_lang < 0) lang_reload();
    return cur_lang;
}

static const char *tr(const char *en, const char *fr) {
    return ui_lang() == LANG_FR ? fr : en;
}

static int lang_write_one(const char *path, const char *code, int durable) {
    char tmp[256];
    if (snprintf(tmp, sizeof tmp, "%s.new", path) >= (int)sizeof tmp) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    int bad = fprintf(f, "%s\n", code) < 0 || fflush(f) != 0;
    if (!bad && durable) bad = fsync(fileno(f)) != 0;
    bad = (fclose(f) != 0) || bad;
    if (bad || rename(tmp, path)) { unlink(tmp); return -1; }
    return 0;
}

static int lang_save(int lang) {
    if (lang < 0 || lang >= LANG_COUNT) lang = LANG_EN;
    cur_lang = lang;
    const char *code = lang_code(lang);
    mkdir("/etc/own", 0755);
    int r1 = lang_write_one(LANG_SYS_FILE, code, 0);
    int r2 = lang_write_one(LANG_USER_FILE, code, 1);
    sync();
    return (r1 == 0 || r2 == 0) ? 0 : -1;
}

/* ---- localised date formatting -------------------------------------------- */

static const char *const DAYS_EN[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *const DAYS_FR[7] = {"Dimanche", "Lundi", "Mardi", "Mercredi", "Jeudi", "Vendredi", "Samedi"};
static const char *const SDAYS_EN[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const SDAYS_FR[7] = {"Dim", "Lun", "Mar", "Mer", "Jeu", "Ven", "Sam"};

static const char *const MONTHS_EN[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};
static const char *const MONTHS_FR[12] = {
    "janvier", "f\xC3\xA9vrier", "mars", "avril", "mai", "juin",
    "juillet", "ao\xC3\xBBt", "septembre", "octobre", "novembre", ("d\xC3\xA9" "cembre")
};
static const char *const SMONTHS_EN[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char *const SMONTHS_FR[12] = {
    "janv.", "f\xC3\xA9vr.", "mars", "avr.", "mai", "juin",
    "juil.", "ao\xC3\xBBt", "sept.", "oct.", "nov.", ("d\xC3\xA9" "c.")
};

static const char *fmt_weekday(int wday) {
    if (wday < 0 || wday > 6) wday = 0;
    return ui_lang() == LANG_FR ? DAYS_FR[wday] : DAYS_EN[wday];
}

static const char *fmt_short_weekday(int wday) {
    if (wday < 0 || wday > 6) wday = 0;
    return ui_lang() == LANG_FR ? SDAYS_FR[wday] : SDAYS_EN[wday];
}

static const char *fmt_month(int mon) {
    if (mon < 0 || mon > 11) mon = 0;
    return ui_lang() == LANG_FR ? MONTHS_FR[mon] : MONTHS_EN[mon];
}

static const char *fmt_short_month(int mon) {
    if (mon < 0 || mon > 11) mon = 0;
    return ui_lang() == LANG_FR ? SMONTHS_FR[mon] : SMONTHS_EN[mon];
}

/* "Friday, 18 December" (en) or "Vendredi 18 décembre" (fr) */
static void fmt_long_date(const struct tm *tm, char *out, int n) {
    if (!tm) { out[0] = 0; return; }
    if (ui_lang() == LANG_FR)
        snprintf(out, n, "%s %d %s", fmt_weekday(tm->tm_wday), tm->tm_mday, fmt_month(tm->tm_mon));
    else
        snprintf(out, n, "%s, %d %s", fmt_weekday(tm->tm_wday), tm->tm_mday, fmt_month(tm->tm_mon));
}

/* "18 December 2026" (en) or "18 décembre 2026" (fr) */
static void fmt_date_year(const struct tm *tm, char *out, int n) {
    if (!tm) { out[0] = 0; return; }
    snprintf(out, n, "%d %s %d", tm->tm_mday, fmt_month(tm->tm_mon), tm->tm_year + 1900);
}

/* "18 Dec, 22:45" (en) or "18 déc., 22:45" (fr) */
static void fmt_short_datetime(const struct tm *tm, char *out, int n) {
    if (!tm) { out[0] = 0; return; }
    snprintf(out, n, "%d %s, %02d:%02d", tm->tm_mday, fmt_short_month(tm->tm_mon), tm->tm_hour, tm->tm_min);
}

/* App labels shown on the home grid without altering /etc/own/apps. */
static const char *tr_app_label(const char *label) {
    if (ui_lang() != LANG_FR) return label;
    static const struct { const char *en, *fr; } map[] = {
        {"Browser", "Navigateur"},
        {"Sketch", "Dessin"},
        {"Notes", "Notes"},
        {"Books", "Livres"},
        {"Library", "Biblioth\xC3\xA8que"},
        {"Files", "Fichiers"},
        {"Dashboard", "Tableau"},
        {"Chess", "\xC3\x89" "checs"},
        {"Settings", "R\xC3\xA9glages"},
        {"Terminal", "Terminal"},
        {"Wi-Fi", "Wi-Fi"},
        {"SSH", "SSH"},
        {"Quill", "Quill"},
        {"arXiv", "arXiv"},
        {"Doom", "Doom"},
        {"Minecraft", "Minecraft"},
        {"TriKing", "TriKing"},
    };
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++)
        if (!strcmp(label, map[i].en)) return map[i].fr;
    return label;
}

/* Battery status string from sysfs / board.h ("Charging", "Full", "Discharging"). */
static const char *tr_battery_status(const char *st) {
    if (ui_lang() != LANG_FR) return st;
    if (!strcmp(st, "Charging")) return "En charge";
    if (!strcmp(st, "Full")) return "Pleine";
    if (!strcmp(st, "Discharging")) return "Sur batterie";
    return st;
}

#endif
