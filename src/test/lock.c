/* Host regression test for the passcode (lock.h): the saved hash and the
 * check against it, which codes are allowed, the wait after wrong codes, the
 * wrong-code count kept between apps, and which wakes skip the passcode.
 * Usage: lock <scratch dir> */
#define _GNU_SOURCE
static char passcode_path[600], state_path[600], grace_path[600];
#define PASSCODE_FILE passcode_path
#define LOCK_STATE state_path
#define GRACE_FILE grace_path
#include "../ui/ui.h"
#include "../ui/lock.h"

static unsigned checks;
static void check(int ok, const char *what) {
    ++checks;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (f) { fputs(text, f); fclose(f); }
}

static char *slurp(const char *path) {
    static char buf[512];
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = 0;
    return buf;
}

static void codes(void) {
    check(!passcode_valid(""), "empty code");
    check(!passcode_valid("123"), "3 digits are too few");
    check(passcode_valid("0000"), "4 digits");
    check(passcode_valid("90817263"), "8 digits");
    check(!passcode_valid("123456789"), "9 digits are too many");
    check(!passcode_valid("12a4"), "a letter");
    check(!passcode_valid("12 4"), "a space");
}

static void delays(void) {
    static const int want[][2] = {{0, 0}, {1, 0}, {4, 0}, {5, 30}, {6, 60}, {7, 120}, {8, 240}, {9, 300}, {10, 300}, {1000, 300}};
    for (unsigned i = 0; i < sizeof want / sizeof *want; i++) {
        char what[64];
        snprintf(what, sizeof what, "wait after %d wrong codes", want[i][0]);
        check(passcode_delay(want[i][0]) == want[i][1], what);
    }
}

static void hashes(void) {
    char hash[160], first[160];
    unlink(passcode_path);
    check(!passcode_load(hash, sizeof hash), "no file, no passcode");
    check(passcode_save("2468") == 0, "saved");
    check(passcode_load(hash, sizeof hash), "a saved passcode is set");
    check(!strncmp(hash, "$6$", 3) && strlen(hash) > 80, "a SHA-512 crypt hash");
    check(!strstr(slurp(passcode_path), "2468"), "the code is not in the file");
    check(passcode_matches("2468", hash), "the right code");
    check(!passcode_matches("2469", hash), "one digit off");
    check(!passcode_matches("246", hash), "a prefix");
    check(!passcode_matches("24680", hash), "one digit more");
    check(!passcode_matches("", hash), "nothing");
    snprintf(first, sizeof first, "%s", hash);
    check(passcode_save("2468") == 0 && passcode_load(hash, sizeof hash), "saved again");
    check(strcmp(first, hash) != 0, "a new salt every time");
    check(passcode_matches("2468", hash) && !passcode_matches("2468", "$6$other$x"), "each hash has its salt");

    /* The owner may edit the file on a computer. */
    char crlf[200];
    snprintf(crlf, sizeof crlf, "%s\r\n", first);
    put(passcode_path, crlf);
    check(passcode_load(hash, sizeof hash) && passcode_matches("2468", hash), "Windows line ends");
    put(passcode_path, "2468\n");
    check(!passcode_load(hash, sizeof hash), "a code in plain text is not a passcode");
    put(passcode_path, "");
    check(!passcode_load(hash, sizeof hash), "an empty file is no passcode");

    check(passcode_clear() == 0 && access(passcode_path, F_OK) != 0, "turned off");
    check(passcode_clear() == 0, "turning it off twice");
}

static void wrong_codes(void) {
    unlink(state_path);
    lock_state s = lock_load();
    check(s.fails == 0 && s.until == 0, "no wrong codes yet");
    for (int i = 0; i < 4; i++) lock_wrong(&s, 1000);
    check(s.fails == 4 && s.until == 1000, "the first wrong codes don't wait");
    lock_wrong(&s, 2000);
    check(s.fails == 5 && s.until == 32000, "the fifth waits 30 s");
    lock_state again = lock_load();
    check(again.fails == 5 && again.until == 32000, "kept for the next app");
    lock_wrong(&again, 40000);
    check(again.fails == 6 && again.until == 100000, "the sixth waits 60 s");
    lock_right();
    s = lock_load();
    check(s.fails == 0 && s.until == 0, "the right code starts over");
    put(state_path, "junk\n");
    s = lock_load();
    check(s.fails == 0 && s.until == 0, "an unreadable count starts over");
    put(state_path, "-3 50\n");
    s = lock_load();
    check(s.fails == 0 && s.until == 0, "a negative count starts over");
}

static void grace(void) {
    unlink(grace_path);
    check(grace_load() == 5, "5 minutes until the owner picks");
    check(grace_save(15) == 0 && grace_load() == 15, "15 minutes kept");
    check(grace_save(0) == 0 && grace_load() == 0, "never skipping kept");
    put(grace_path, "junk\n");
    check(grace_load() == 5, "an unreadable setting is 5 minutes");
    put(grace_path, "-1\n");
    check(grace_load() == 5, "a negative setting is 5 minutes");

    check(!lock_graced(-1, 5, 0), "boot always asks");
    check(lock_graced(0, 5, 0), "a moment asleep");
    check(lock_graced(299, 5, 0), "just under 5 minutes");
    check(!lock_graced(300, 5, 0), "5 minutes asleep asks");
    check(!lock_graced(4000, 5, 0), "an hour asleep asks");
    check(lock_graced(59, 1, 0) && !lock_graced(60, 1, 0), "the 1 minute setting");
    check(lock_graced(899, 15, 0) && !lock_graced(900, 15, 0), "the 15 minute setting");
    check(!lock_graced(0, 0, 0), "never skipping");
    check(!lock_graced(10, 5, 1), "a wrong code before the sleep asks");
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    snprintf(passcode_path, sizeof passcode_path, "%s/passcode", argv[1]);
    snprintf(state_path, sizeof state_path, "%s/lock", argv[1]);
    snprintf(grace_path, sizeof grace_path, "%s/passcode-grace", argv[1]);
    codes();
    delays();
    hashes();
    wrong_codes();
    grace();
    printf("PASS lock: %u checks\n", checks);
    return 0;
}
