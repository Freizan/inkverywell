/* main.c: fileserver command line and daemon entry point.
 *
 * Usage:
 *   fileserver start            start in the background and print status
 *   fileserver stop             ask the running server to stop
 *   fileserver status [--json]  state, URL, PIN and remaining idle time
 *   fileserver url              print http://<ip>:<port>
 *   fileserver qr [url]         print a QR code for the URL (ASCII)
 *   fileserver pin              print the PIN (creating one if needed)
 *   fileserver pin random       generate a new 6-digit PIN
 *   fileserver pin <6 digits>   set and enable a PIN
 *   fileserver pin on|off       enable or disable PIN authentication
 *   fileserver --foreground     run the HTTP server in the foreground
 */
#include "config.h"
#include "http.h"
#include "qr.h"
#include "server.h"
#include "util.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int ctl_cmd(const char *cmd, sbuf *out) {
    sb_init(out);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(FS_SOCK_PATH) >= sizeof sa.sun_path) { close(fd); return -1; }
    snprintf(sa.sun_path, sizeof sa.sun_path, "%s", FS_SOCK_PATH);
    struct timeval tv = {3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa)) { close(fd); return -1; }
    char line[160];
    int n = snprintf(line, sizeof line, "%s\n", cmd);
    if (http_send_all(fd, line, (size_t)n)) { close(fd); return -1; }
    char buf[4096];
    for (;;) {
        ssize_t r = recv(fd, buf, sizeof buf, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            sb_free(out);
            return -1;
        }
        if (r == 0) break;
        if (out->len > 65536) break;
        if (sb_addn(out, buf, (size_t)r)) { close(fd); sb_free(out); return -1; }
    }
    close(fd);
    while (out->len && (out->data[out->len - 1] == '\n' || out->data[out->len - 1] == '\r')) out->data[--out->len] = 0;
    return 0;
}

static const char *self_path(const char *argv0, char *buf, size_t n) {
    ssize_t r = readlink("/proc/self/exe", buf, n - 1);
    if (r > 0) { buf[r] = 0; return buf; }
    if (argv0 && *argv0) { snprintf(buf, n, "%s", argv0); return buf; }
    return NULL;
}

static void print_status_human(const char *json) {
    char state[32] = "stopped", url[160] = "", pin[32] = "", ip[64] = "", roots[160] = "";
    long long port = 0, idle = 0, remaining = 0, files = 0, bytes = 0;
    int required = 0;
    if (json_get_string(json, "state", state, sizeof state)) snprintf(state, sizeof state, "stopped");
    if (!strcmp(state, "stopped")) {
        printf("fileserver is stopped\n");
        return;
    }
    json_get_string(json, "url", url, sizeof url);
    json_get_string(json, "ip", ip, sizeof ip);
    json_get_string(json, "pin", pin, sizeof pin);
    json_get_ll(json, "port", &port);
    json_get_ll(json, "idle_s", &idle);
    json_get_ll(json, "remaining_s", &remaining);
    json_get_bool(json, "pin_required", &required);
    const char *lib = strstr(json, "\"library\":");
    if (lib) lib = strchr(lib, '{');
    if (lib) {
        json_get_ll(lib, "files", &files);
        json_get_ll(lib, "bytes", &bytes);
    }
    (void)roots;
    printf("state: running\n");
    printf("url: %s\n", url[0] ? url : "(waiting for Wi-Fi)");
    printf("pin: %s (%s)\n", pin[0] ? pin : "-", required ? "required" : "not required");
    printf("idle: %llds left of %llds\n", remaining, idle);
    printf("library: %lld book%s, %lld bytes\n", files, files == 1 ? "" : "s", bytes);
}

static int status_json(sbuf *out, int *running) {
    int r = ctl_cmd("status", out);
    *running = r == 0;
    if (r == 0) return 0;
    sb_init(out);
    fs_config c;
    int have = config_load(&c) == 0;
    sb_addf(out, "{\"state\":\"stopped\",\"url\":\"\",\"ip\":\"\",\"port\":0,\"idle_s\":%d,\"remaining_s\":0,"
                 "\"pin_required\":%s,\"pin\":",
            have ? c.idle_s : 0, have && c.pin_required ? "true" : "false");
    sb_add_json_string(out, have ? c.pin : "");
    sb_add(out, ",\"roots\":[");
    if (have)
        for (int i = 0; i < c.nroots; i++) {
            if (i) sb_add(out, ",");
            sb_add_json_string(out, c.roots[i].name);
        }
    sb_add(out, "],\"library\":{\"state\":\"idle\",\"files\":0,\"bytes\":0,\"scanned_at\":0}}");
    return 0;
}

static int cmd_status(int json_mode) {
    sbuf b;
    int running = 0;
    status_json(&b, &running);
    if (json_mode) printf("%s\n", b.data ? b.data : "{}");
    else print_status_human(b.data ? b.data : "{}");
    sb_free(&b);
    return running ? 0 : 1;
}

static int wait_for_socket(int want_up, int ms) {
    for (int i = 0; i < ms / 50; i++) {
        struct stat st;
        int up = stat(FS_SOCK_PATH, &st) == 0;
        if (up == want_up) return 0;
        usleep(50000);
    }
    return -1;
}

static int cmd_start(const char *argv0) {
    sbuf b;
    int running = 0;
    status_json(&b, &running);
    if (running) {
        print_status_human(b.data ? b.data : "{}");
        sb_free(&b);
        return 0;
    }
    sb_free(&b);
    mkdir(FS_RUNTIME_DIR, 0755);
    char exe[4096];
    if (!self_path(argv0, exe, sizeof exe)) {
        fprintf(stderr, "fileserver: cannot find my own executable\n");
        return 1;
    }
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "fileserver: fork: %s\n", strerror(errno));
        return 1;
    }
    if (pid == 0) {
        setsid();
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            dup2(null, 2);
            if (null > 2) close(null);
        }
        for (int fd = 3; fd < 256; fd++) close(fd);
        execl(exe, "fileserver", "--foreground", (char *)0);
        _exit(127);
    }
    for (int i = 0; i < 80; i++) {
        usleep(50000);
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) == pid) {
            fprintf(stderr, "fileserver: failed to start\n");
            return 1;
        }
        sbuf s;
        if (ctl_cmd("status", &s) == 0) {
            print_status_human(s.data ? s.data : "{}");
            sb_free(&s);
            return 0;
        }
        sb_free(&s);
    }
    kill(pid, SIGTERM);
    fprintf(stderr, "fileserver: failed to start\n");
    return 1;
}

static int cmd_stop(void) {
    sbuf b;
    if (ctl_cmd("stop", &b) == 0) {
        sb_free(&b);
        wait_for_socket(0, 2500);
        printf("fileserver stopped\n");
        return 0;
    }
    sb_free(&b);
    printf("fileserver is not running\n");
    return 0;
}

static int cmd_pin(int argc, char **argv) {
    fs_config c;
    if (config_load(&c)) {
        fprintf(stderr, "fileserver: could not load configuration\n");
        return 1;
    }
    if (argc < 3) {
        if (config_ensure_pin(&c)) { fprintf(stderr, "fileserver: could not create PIN\n"); return 1; }
        printf("%s\n", c.pin);
        return 0;
    }
    const char *arg = argv[2];
    if (!strcmp(arg, "random")) {
        char old[FS_MAX_PIN];
        snprintf(old, sizeof old, "%s", c.pin);
        char fresh[FS_MAX_PIN] = "";
        for (int tries = 0; tries < 32; tries++) {
            unsigned char rnd[4];
            if (rand_bytes(rnd, sizeof rnd)) continue;
            unsigned v = ((unsigned)rnd[0] << 24 | (unsigned)rnd[1] << 16 | (unsigned)rnd[2] << 8 | rnd[3]) % 1000000u;
            snprintf(fresh, sizeof fresh, "%06u", v);
            if (!config_pin_valid(old) || strcmp(fresh, old)) break;
            fresh[0] = 0;
        }
        if (!fresh[0] || config_set_pin(&c, fresh) || config_set_pin_required(&c, 1)) {
            fprintf(stderr, "fileserver: could not create PIN\n");
            return 1;
        }
        printf("%s\n", c.pin);
        return 0;
    }
    if (!strcmp(arg, "on")) {
        if (config_set_pin_required(&c, 1)) { fprintf(stderr, "fileserver: could not enable PIN\n"); return 1; }
        printf("%s\n", c.pin);
        return 0;
    }
    if (!strcmp(arg, "off")) {
        if (config_set_pin_required(&c, 0)) { fprintf(stderr, "fileserver: could not disable PIN\n"); return 1; }
        printf("off\n");
        return 0;
    }
    if (!config_pin_valid(arg)) {
        fprintf(stderr, "fileserver: PIN must be 6 digits\n");
        return 1;
    }
    if (config_set_pin(&c, arg) || config_set_pin_required(&c, 1)) {
        fprintf(stderr, "fileserver: could not save PIN\n");
        return 1;
    }
    printf("%s\n", c.pin);
    return 0;
}

static int cmd_qr(int argc, char **argv) {
    char url[256] = "";
    if (argc >= 3) {
        snprintf(url, sizeof url, "%s", argv[2]);
    } else {
        sbuf b;
        int running = 0;
        status_json(&b, &running);
        if (!running) {
            sb_free(&b);
            fprintf(stderr, "fileserver: not running\n");
            return 1;
        }
        json_get_string(b.data, "url", url, sizeof url);
        sb_free(&b);
        if (!url[0]) {
            fprintf(stderr, "fileserver: no network address yet\n");
            return 1;
        }
    }
    fs_qr q;
    if (qr_encode(url, &q)) {
        fprintf(stderr, "fileserver: URL is too long for the QR encoder\n");
        return 1;
    }
    qr_print_ascii(&q);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: fileserver start|stop|status [--json]|url|qr [url]|pin [random|on|off|PIN]|--foreground\n");
        return 2;
    }
    const char *cmd = argv[1];
    if (!strcmp(cmd, "--foreground")) {
        fs_config c;
        if (config_load(&c)) {
            fprintf(stderr, "fileserver: could not load configuration\n");
            return 1;
        }
        return server_run(&c);
    }
    if (!strcmp(cmd, "start")) return cmd_start(argv[0]);
    if (!strcmp(cmd, "stop")) return cmd_stop();
    if (!strcmp(cmd, "status")) return cmd_status(argc >= 3 && !strcmp(argv[2], "--json"));
    if (!strcmp(cmd, "url")) {
        sbuf b;
        int running = 0;
        status_json(&b, &running);
        char url[256] = "";
        if (running) json_get_string(b.data, "url", url, sizeof url);
        sb_free(&b);
        if (!url[0]) return 1;
        printf("%s\n", url);
        return 0;
    }
    if (!strcmp(cmd, "qr")) return cmd_qr(argc, argv);
    if (!strcmp(cmd, "pin")) return cmd_pin(argc, argv);
    fprintf(stderr, "fileserver: unknown command '%s'\n", cmd);
    return 2;
}
