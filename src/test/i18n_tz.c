/* Host regression test for the i18n helpers and the Settings app's pure
 * time-zone and manual-date helpers: language persistence and fallback,
 * English/French date strings, zone1970.tab parsing, time-zone apply and
 * validation, and leap-year day counts. Usage: i18n_tz <scratch dir> */
#define _GNU_SOURCE
#define main settings_main
#include "../ui/settings.c"
#undef main

static unsigned checks;
static void check(int ok, const char *what) {
    ++checks;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "can't write %s\n", path); exit(2); }
    fputs(text, f);
    fclose(f);
}

static int file_is(const char *path, const char *want) {
    char buf[64] = "";
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(buf, sizeof buf, f)) buf[0] = 0;
    fclose(f);
    return !strcmp(buf, want);
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const char *work = argv[1];
    char p[512];

    /* ---- language persistence and fallback ------------------------------- */
    snprintf(p, sizeof p, "mkdir -p '%s/etc/own'", work);
    if (system(p) != 0) return 2;
    unlink(LANG_USER_FILE);
    unlink(LANG_SYS_FILE);
    lang_reload();
    check(ui_lang() == LANG_EN, "no language file means English");

    check(lang_save(LANG_FR) == 0, "saving French works");
    check(file_is(LANG_USER_FILE, "fr\n") && file_is(LANG_SYS_FILE, "fr\n"), "both copies hold fr");
    cur_lang = -1;
    check(ui_lang() == LANG_FR, "reloaded as French");

    unlink(LANG_USER_FILE);
    cur_lang = -1;
    check(ui_lang() == LANG_FR, "the system copy is the fallback");
    check(!strcmp(tr("General", "Général"), "Général"), "tr picks French");

    unlink(LANG_SYS_FILE);
    cur_lang = -1;
    check(ui_lang() == LANG_EN, "no copies left means English");
    write_file(LANG_USER_FILE, "es\n");
    cur_lang = -1;
    check(ui_lang() == LANG_EN, "an unknown language falls back to English");
    check(lang_parse("FR\n") == LANG_FR && lang_parse("  fr") == LANG_FR && lang_parse("english") == LANG_EN,
          "language parsing accepts fr in any case");
    check(lang_save(LANG_EN) == 0 && file_is(LANG_USER_FILE, "en\n"), "English is saved too");
    check(!strcmp(tr_app_label("Settings"), "Settings"), "English app labels stay as they are");
    lang_save(LANG_FR);
    check(!strcmp(tr_app_label("Settings"), "Réglages") && !strcmp(tr_app_label("Books"), "Livres") &&
              !strcmp(tr_app_label("Wi-Fi"), "Wi-Fi"),
          "French app labels, and unknown names untouched");
    check(!strcmp(tr_app_label("Library"), "Bibliothèque") && !strcmp(tr_app_label("Files"), "Fichiers") &&
              !strcmp(tr_app_label("Dashboard"), "Tableau"),
          "Library, Files and Dashboard labels are translated");
    check(!strcmp(tr("Enter the passcode", "Saisissez le code d'accès"), "Saisissez le code d'accès") &&
              !strcmp(tr("Locked", "Verrouillé"), "Verrouillé") &&
              !strcmp(tr("Auto-stop", "Arrêt auto"), "Arrêt auto") &&
              !strcmp(tr("Library", "Bibliothèque"), "Bibliothèque"),
          "Lock and Files screen strings are translated");
    check(!strcmp(tr_battery_status("Charging"), "En charge") && !strcmp(tr_battery_status("Full"), "Pleine") &&
              !strcmp(tr_battery_status("Discharging"), "Sur batterie"),
          "battery states in French");

    /* ---- localised dates -------------------------------------------------- */
    setenv("TZ", "UTC", 1);
    tzset();
    struct tm tm = {0};
    tm.tm_year = 2026 - 1900;
    tm.tm_mon = 11;
    tm.tm_mday = 18;
    tm.tm_hour = 22;
    tm.tm_min = 45;
    tm.tm_isdst = -1;
    mktime(&tm);
    check(tm.tm_wday == 5, "18 December 2026 is a Friday");
    char out[128];

    cur_lang = LANG_EN;
    fmt_long_date(&tm, out, sizeof out);
    check(!strcmp(out, "Friday, 18 December"), "English long date");
    fmt_date_year(&tm, out, sizeof out);
    check(!strcmp(out, "18 December 2026"), "English date with year");
    fmt_short_datetime(&tm, out, sizeof out);
    check(!strcmp(out, "18 Dec, 22:45"), "English short date and time");
    check(!strcmp(fmt_short_weekday(tm.tm_wday), "Fri") && !strcmp(fmt_month(tm.tm_mon), "December"),
          "English weekday and month");

    cur_lang = LANG_FR;
    fmt_long_date(&tm, out, sizeof out);
    check(!strcmp(out, "Vendredi 18 décembre"), "French long date");
    fmt_date_year(&tm, out, sizeof out);
    check(!strcmp(out, "18 décembre 2026"), "French date with year");
    fmt_short_datetime(&tm, out, sizeof out);
    check(!strcmp(out, "18 déc., 22:45"), "French short date and time");
    check(!strcmp(fmt_short_weekday(tm.tm_wday), "Ven") && !strcmp(fmt_month(tm.tm_mon), "décembre"),
          "French weekday and month");

    /* French accents are real UTF-8 bytes, not Latin-1. */
    check(!strcmp(tr("Clock synced", "Heure synchronisée"), "Heure synchronisée") &&
              strlen(tr("Clock synced", "Heure synchronisée")) == strlen("Heure synchronis") + 3,
          "French strings are UTF-8");

    /* ---- zone list parsing ------------------------------------------------ */
    snprintf(p, sizeof p, "%s/zoneinfo", work);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/zoneinfo/Europe", work);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/zoneinfo/America", work);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/zoneinfo/Asia", work);
    mkdir(p, 0755);
    static const char *const zones_ok[] = {
        "Europe/Paris", "Europe/Berlin", "America/Toronto", "America/New_York", "Asia/Tokyo"};
    for (unsigned i = 0; i < sizeof zones_ok / sizeof *zones_ok; i++) {
        snprintf(p, sizeof p, "%s/%s", ZONEINFO_DIR, zones_ok[i]);
        write_file(p, "TZif-fake\n");
    }
    write_file(ZONE_TAB,
               "# tzdb timezone descriptions\n"
               "\n"
               "FR\tCE\tEurope/Paris\n"
               "DE\tEU\tEurope/Berlin\n"
               "CA\tNA\tAmerica/Toronto\n"
               "US\tNA\tAmerica/New_York\n"
               "JP\tAS\tAsia/Tokyo\n"
               "FR\tCE\tEurope/Paris\n"
               "XX\tEU\tEurope/Ghost\n"
               "UTC\t-\tUTC\n"
               "bad line without tabs\n");
    nzones = 0;
    load_zones();
    check(nzones == 6, "UTC plus each valid unique zone once");
    check(!strcmp(zones[0], "UTC"), "UTC is first");
    static const char *const expect[] = {"America/New_York", "America/Toronto", "Asia/Tokyo", "Europe/Berlin", "Europe/Paris"};
    for (int i = 0; i < 5; i++) check(!strcmp(zones[i + 1], expect[i]), "zones sorted and de-duplicated");

    char city[64];
    zone_city_label("America/New_York", city, sizeof city);
    check(!strcmp(city, "New York"), "city label drops the region and underscores");
    zone_city_label("UTC", city, sizeof city);
    check(!strcmp(city, "UTC"), "a zone without a slash is its own label");
    check(substr_ci("America/New_York", "york") && substr_ci("Europe/Paris", "") && !substr_ci("Europe/Paris", "tokyo"),
          "case-insensitive search");

    check(apply_timezone("Europe/Paris") == 0, "applying a zone works");
    check(!strcmp(getenv("TZ"), "Europe/Paris"), "TZ is set for the process");
    check(file_is(TZ_USER_FILE, "Europe/Paris\n") && file_is(TZ_SYS_FILE, "Europe/Paris\n"),
          "the zone is saved in both places");
    check(file_is(LOCALTIME_FILE, "TZif-fake\n"), "localtime is copied");
    check(apply_timezone("../etc/passwd") != 0 && apply_timezone("/etc/passwd") != 0 &&
              apply_timezone("Europe/Ghost") != 0 && apply_timezone("") != 0,
          "invalid or missing zones are refused");

    char off[24];
    struct tm z = {0};
    z.tm_gmtoff = 5 * 3600 + 30 * 60;
    format_utc_offset(&z, off, sizeof off);
    check(!strcmp(off, "UTC+05:30"), "positive UTC offset");
    z.tm_gmtoff = -(3 * 3600 + 30 * 60);
    format_utc_offset(&z, off, sizeof off);
    check(!strcmp(off, "UTC-03:30"), "negative UTC offset");

    char prev[64];
    preview_zone("UTC", 0, prev, sizeof prev);
    check(!strcmp(prev, "00:00 (UTC+00:00)"), "zone preview shows local time and offset");
    check(!strcmp(getenv("TZ"), "Europe/Paris"), "preview restores the current zone");

    /* ---- manual date day counts ------------------------------------------- */
    check(days_in_month(2024, 2) == 29, "2024 is a leap year");
    check(days_in_month(2026, 2) == 28, "2026 is not");
    check(days_in_month(2000, 2) == 29, "2000 is a leap year");
    check(days_in_month(1900, 2) == 28, "1900 is not");
    check(days_in_month(2026, 4) == 30 && days_in_month(2026, 12) == 31 && days_in_month(2026, 1) == 31,
          "30- and 31-day months");
    check(days_in_month(2026, 0) == 31 && days_in_month(2026, 13) == 31, "out-of-range months default to 31");

    printf("PASS i18n & time zone: %u checks\n", checks);
    return 0;
}
