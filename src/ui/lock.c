/* lock: the lock screen. Exits 0 once the passcode (lock.h) is typed, or at
 * once when none is set, and 1 when the Kindle should sleep again: the power
 * button, or a minute without a touch. home runs it at boot, and sleep_now
 * whenever the Kindle wakes (sleep.h). */
#include "ui.h"
#include "lock.h"

int main(void) {
    char hash[160], code[PASSCODE_MAX + 1];
    if (!passcode_load(hash, sizeof hash)) return 0;
    if (fb_open() || fonts_load()) return 0;
    idle_hook = 0; /* this screen sleeps by exiting 1 instead */
    input_open();
    lock_state s = lock_load();
    const char *msg = s.fails ? "Wrong passcode, try again" : "Enter the passcode";
    for (;;) {
        if (keypad("Locked", msg, code, 0, s.until) < 0) return 1;
        if (passcode_matches(code, hash)) { lock_right(); return 0; }
        lock_wrong(&s, mono_ms());
        msg = "Wrong passcode, try again";
    }
}
