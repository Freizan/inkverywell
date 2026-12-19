/* lock: the lock screen. Exits 0 once the passcode (lock.h) is typed, or at
 * once when none is set or the Kindle slept only a short while, and 1 when
 * it should sleep again: the power button, or a minute without a touch.
 * home runs it at boot, and sleep_now whenever the Kindle wakes (sleep.h),
 * with the seconds it slept.
 * Usage: lock [seconds asleep] */
#include "ui.h"
#include "lock.h"

int main(int argc, char **argv) {
    char hash[160], code[PASSCODE_MAX + 1];
    if (!passcode_load(hash, sizeof hash)) return 0;
    lock_state s = lock_load();
    if (lock_graced(argc > 1 ? atol(argv[1]) : -1, grace_load(), s.fails)) return 0;
    if (fb_open() || fonts_load()) return 0; /* it can't ask without a screen */
    idle_hook = 0; /* this screen sleeps by exiting 1 instead */
    input_open();
    const char *msg = s.fails ? tr("Wrong passcode, try again", "Code incorrect, r\xC3\xA9" "essayez")
                              : tr("Enter the passcode", "Saisissez le code d'acc\xC3\xA8s");
    for (;;) {
        if (keypad(tr("Locked", "Verrouill\xC3\xA9"), msg, code, 0, s.until) < 0) return 1;
        if (passcode_matches(code, hash)) { lock_right(); return 0; }
        lock_wrong(&s, mono_ms());
        msg = tr("Wrong passcode, try again", "Code incorrect, r\xC3\xA9" "essayez");
    }
}
