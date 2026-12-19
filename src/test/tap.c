/* tap: injects one finger tap at (x, y) into the touch panel's event node, or
 * a power button press, so the UI can be driven over SSH.
 * Usage: tap x y   or   tap drag x0 y0 x1 y1 [steps]   or   tap power */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>

static void emit(int fd, int type, int code, int value) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = type; e.code = code; e.value = value;
    write(fd, &e, sizeof e);
}

/* The touch panel: the first node with multitouch axes, as input_open() in
 * eink.h picks it. Its number differs between models (event2 on the PW4). */
static int touch_open(void) {
    for (int n = 0; n < 8; n++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/input/event%d", n);
        int fd = open(path, O_WRONLY);
        struct input_absinfo ax;
        if (fd >= 0 && ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 && ax.maximum > 0) return fd;
        if (fd >= 0) close(fd);
    }
    return -1;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "power") == 0) {
        int fd = open(argc > 2 ? argv[2] : "/dev/input/event0", O_WRONLY);
        if (fd < 0) return 1;
        emit(fd, EV_KEY, KEY_POWER, 1);
        emit(fd, EV_SYN, SYN_REPORT, 0);
        usleep(80000);
        emit(fd, EV_KEY, KEY_POWER, 0);
        emit(fd, EV_SYN, SYN_REPORT, 0);
        return 0;
    }
    if (argc >= 6 && strcmp(argv[1], "drag") == 0) {
        int steps = argc > 6 ? atoi(argv[6]) : 30;
        if (steps <= 0) return 2;
        int fd = touch_open();
        int x0 = atoi(argv[2]), y0 = atoi(argv[3]), x1 = atoi(argv[4]), y1 = atoi(argv[5]);
        if (fd < 0) return 1;
        emit(fd, EV_ABS, ABS_MT_TRACKING_ID, 78);
        for (int i = 0; i <= steps; i++) {
            emit(fd, EV_ABS, ABS_MT_POSITION_X, x0 + (x1 - x0) * i / steps);
            emit(fd, EV_ABS, ABS_MT_POSITION_Y, y0 + (y1 - y0) * i / steps);
            emit(fd, EV_SYN, SYN_REPORT, 0);
            usleep(12000);
        }
        emit(fd, EV_ABS, ABS_MT_TRACKING_ID, -1);
        emit(fd, EV_SYN, SYN_REPORT, 0);
        return 0;
    }
    if (argc < 3) return 2;
    int fd = argc > 3 ? open(argv[3], O_WRONLY) : touch_open();
    if (fd < 0) return 1;
    emit(fd, EV_ABS, ABS_MT_TRACKING_ID, 77);
    emit(fd, EV_ABS, ABS_MT_POSITION_X, atoi(argv[1]));
    emit(fd, EV_ABS, ABS_MT_POSITION_Y, atoi(argv[2]));
    emit(fd, EV_SYN, SYN_REPORT, 0);
    usleep(80000);
    emit(fd, EV_ABS, ABS_MT_TRACKING_ID, -1);
    emit(fd, EV_SYN, SYN_REPORT, 0);
    return 0;
}
