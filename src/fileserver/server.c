/* server.c: small HTTP server for the fileserver. The parent only accepts
 * connections and watches the activity timer; each request runs in a child
 * process, which shares activity and library counters through mmap. */
#include "server.h"
#include "auth.h"
#include "fsops.h"
#include "http.h"
#include "libscan.h"
#include "multipart.h"
#include "util.h"
#include "web.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t sig_stop;

static void on_signal(int sig) {
    (void)sig;
    sig_stop = 1;
}

static void touch_activity(void *ctx) {
    fs_shared *sh = ctx;
    sh->last_activity = (int)time(NULL);
}

/* ---- shared authentication state ----------------------------------------- */

static void auth_state_lock(fs_shared *sh) {
    while (__atomic_exchange_n(&sh->auth_lock, 1, __ATOMIC_ACQUIRE)) {
        struct timespec ts = {0, 1000 * 1000};
        nanosleep(&ts, NULL);
    }
}

static void auth_state_unlock(fs_shared *sh) {
    __atomic_store_n(&sh->auth_lock, 0, __ATOMIC_RELEASE);
}

/* Checks the PIN while serialising failed-attempt counters across the forked
 * workers. Returns 1 on success, 0 on a wrong PIN and -1 while locked out. */
static int auth_pin_attempt(fs_shared *sh, const fs_config *cfg, const char *pin) {
    auth_state_lock(sh);
    int now = (int)time(NULL);
    if (sh->lockout_until && now >= sh->lockout_until) {
        sh->lockout_until = 0;
        sh->failed_logins = 0;
    }
    if (sh->lockout_until > now) {
        auth_state_unlock(sh);
        return -1;
    }
    if (auth_pin_equals(pin, cfg->pin)) {
        sh->failed_logins = 0;
        sh->lockout_until = 0;
        sh->lockout_level = 0;
        auth_state_unlock(sh);
        return 1;
    }
    sh->failed_logins++;
    if (sh->failed_logins >= 5) {
        static const int backoff[] = {5, 15, 60};
        int level = sh->lockout_level < 3 ? sh->lockout_level : 3;
        if (sh->lockout_level < 3) sh->lockout_level++;
        sh->lockout_until = now + backoff[level < 3 ? level : 2];
        sh->failed_logins = 0;
    }
    auth_state_unlock(sh);
    return 0;
}

static int ip_of(const char *ifname, char *out, size_t outn) {
    struct ifreq r;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    int ok = -1;
    memset(&r, 0, sizeof r);
    strncpy(r.ifr_name, ifname, IFNAMSIZ - 1);
    if (s >= 0 && ioctl(s, SIOCGIFADDR, &r) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&r.ifr_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, out, outn)) ok = 0;
    }
    if (s >= 0) close(s);
    return ok;
}

static void refresh_library(const fs_config *cfg, fs_shared *sh) {
    fs_library lib;
    libscan_scan(cfg, &lib);
    sh->library_files = lib.files;
    sh->library_bytes = lib.bytes;
    sh->library_scanned_at = (int)lib.scanned_at;
}

/* ---- control socket ------------------------------------------------------- */

static void control_status(const fs_config *cfg, fs_shared *sh, sbuf *out) {
    char ip[64] = "";
    if (ip_of("wlan0", ip, sizeof ip) && ip_of("usb0", ip, sizeof ip)) {
        if (!strcmp(cfg->bind_addr, "127.0.0.1")) snprintf(ip, sizeof ip, "%s", "127.0.0.1");
        else ip[0] = 0;
    }
    int now = (int)time(NULL);
    int remaining = cfg->idle_s - (now - sh->last_activity);
    if (remaining < 0) remaining = 0;
    char url[128] = "";
    if (ip[0]) snprintf(url, sizeof url, "http://%s:%d", ip, sh->port);
    sb_add(out, "{\"state\":\"running\",\"url\":");
    sb_add_json_string(out, url);
    sb_add(out, ",\"ip\":");
    sb_add_json_string(out, ip);
    sb_addf(out, ",\"port\":%d,\"idle_s\":%d,\"remaining_s\":%d,\"pin_required\":%s,\"pin\":",
            sh->port, cfg->idle_s, remaining, cfg->pin_required ? "true" : "false");
    sb_add_json_string(out, cfg->pin);
    sb_add(out, ",\"roots\":[");
    for (int i = 0; i < cfg->nroots; i++) {
        if (i) sb_add(out, ",");
        sb_add_json_string(out, cfg->roots[i].name);
    }
    sb_addf(out, "],\"library\":{\"state\":\"%s\",\"files\":%d,\"bytes\":%lld,\"scanned_at\":%d},",
            sh->library_scanned_at ? "ready" : "idle", sh->library_files, sh->library_bytes, sh->library_scanned_at);
    sb_addf(out, "\"max_upload_mb\":%d,\"max_files\":%d}", cfg->max_upload_mb, cfg->max_files);
}

static void handle_control(int fd, const fs_config *cfg, fs_shared *sh) {
    struct timeval tv = {1, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char line[128];
    ssize_t n = recv(fd, line, sizeof line - 1, 0);
    if (n <= 0) return;
    line[n] = 0;
    for (char *p = line; *p; p++) if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') { *p = 0; break; }
    sbuf b;
    sb_init(&b);
    if (!strcmp(line, "status")) {
        control_status(cfg, sh, &b);
        http_send_all(fd, b.data ? b.data : "{}", b.len);
        http_send_all(fd, "\n", 1);
    } else if (!strcmp(line, "stop")) {
        sh->stop = 1;
        const char *ok = "{\"ok\":true}\n";
        http_send_all(fd, ok, strlen(ok));
    } else if (!strcmp(line, "ping")) {
        const char *ok = "{\"ok\":true}\n";
        http_send_all(fd, ok, strlen(ok));
    } else {
        const char *bad = "{\"error\":\"unknown command\"}\n";
        http_send_all(fd, bad, strlen(bad));
    }
    sb_free(&b);
}

/* ---- request helpers ------------------------------------------------------ */

static int body_value(const char *body, size_t len, const char *ctype, const char *key, char *out, size_t outn) {
    (void)len;
    int json = (ctype && mime_is(ctype, "application/json")) || (body && *body == '{');
    if (json) return json_get_string(body, key, out, outn);
    return form_get(body, key, out, outn);
}

static int body_bool(const char *body, size_t len, const char *ctype, const char *key, int *out) {
    (void)len;
    int json = (ctype && mime_is(ctype, "application/json")) || (body && *body == '{');
    if (json) return json_get_bool(body, key, out);
    char val[32];
    if (form_get(body, key, val, sizeof val)) return -1;
    *out = !strcmp(val, "1") || !strcasecmp(val, "true") || !strcasecmp(val, "yes") || !strcasecmp(val, "on");
    return 0;
}

static void send_csp(int fd, int status, const char *ctype, const char *body, size_t len) {
    const char *extra = NULL;
    if (mime_is(ctype, "text/html"))
        extra = "Content-Security-Policy: default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'\r\n";
    http_response(fd, status, ctype, body, len, extra);
}

static int handle_api_files(int fd, const fs_config *cfg, const fs_shared *sh, http_conn *c) {
    char path[FS_VPATH_MAX + 1] = "";
    int q = query_find(c->query, "path", path, sizeof path);
    if (q < 0) {
        http_error(fd, 400, "Invalid path");
        return -1;
    }
    if (q == 0) path[0] = 0;
    fs_listing list;
    fs_err fe = {0};
    if (fs_list(cfg, path, &list, &fe)) {
        http_error(fd, fe.status, fe.msg);
        return -1;
    }
    sbuf b;
    sb_init(&b);
    sb_add(&b, "{\"path\":");
    sb_add_json_string(&b, list.path);
    sb_add(&b, ",\"entries\":[");
    sb_addn(&b, list.entries.data ? list.entries.data : "", list.entries.len);
    sb_addf(&b, "],\"free_bytes\":%lld,\"total_bytes\":%lld,\"library\":{\"state\":\"%s\",\"files\":%d,\"bytes\":%lld,\"scanned_at\":%d,\"supported_ext\":[\".pdf\",\".epub\",\".txt\",\".mobi\",\".fb2\",\".cbz\",\".cbt\",\".xps\"]}}",
            list.free_bytes, list.total_bytes, sh->library_scanned_at ? "ready" : "idle", sh->library_files,
            sh->library_bytes, sh->library_scanned_at);
    http_json(fd, 200, b.data ? b.data : "{}", NULL);
    sb_free(&b);
    fs_list_free(&list);
    return 0;
}

static void handle_login(int fd, const fs_config *cfg, fs_shared *sh, http_conn *c) {
    if (strcmp(c->method, "POST")) { http_error(fd, 405, "Method not allowed"); return; }
    if (c->expect_continue) http_send_continue(fd);
    char *body = NULL;
    size_t len = 0;
    int st = 0;
    char err[160];
    if (http_read_body(c, &body, &len, 4096, &st, err, sizeof err)) {
        http_error(fd, st, err);
        return;
    }
    char pin[32] = "";
    if (body_value(body, len, c->content_type, "pin", pin, sizeof pin)) {
        free(body);
        http_error(fd, 400, "Missing PIN");
        return;
    }
    free(body);
    if (cfg->pin_required) {
        int ar = auth_pin_attempt(sh, cfg, pin);
        if (ar < 0) {
            http_error(fd, 429, "Too many attempts, try again later");
            return;
        }
        if (ar == 0) {
            usleep(250000);
            http_error(fd, 401, "Invalid PIN");
            return;
        }
    }
    sh->last_activity = (int)time(NULL);
    char cookie[200];
    snprintf(cookie, sizeof cookie, "Set-Cookie: inkwell_session=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=86400\r\n",
             sh->session_token);
    http_json(fd, 200, "{\"ok\":true}", cookie);
}

static int require_auth(int fd, const fs_config *cfg, fs_shared *sh, http_conn *c) {
    if (!cfg->pin_required) return 0;
    if (auth_cookie_ok(cfg, sh->session_token, c->cookie)) return 0;
    if (c->pin[0]) {
        int ar = auth_pin_attempt(sh, cfg, c->pin);
        if (ar < 0) {
            http_error(fd, 429, "Too many attempts, try again later");
            return -1;
        }
        if (ar == 1) return 0;
    }
    http_error(fd, 401, "PIN required");
    return -1;
}

static void handle_connection(int fd, const fs_config *cfg, fs_shared *sh) {
    struct timeval tv = {30, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    http_conn *c = calloc(1, sizeof *c);
    if (!c) return;
    c->fd = fd;

    int st = 0;
    char err[160] = "";
    int r = http_read_request(c, &st, err, sizeof err);
    if (r < 0) { free(c); return; }
    if (r > 0) {
        http_error(fd, st, err);
        free(c);
        return;
    }

    if (!strcmp(c->path, "/api/login")) {
        handle_login(fd, cfg, sh, c);
        goto done;
    }
    if (!strcmp(c->method, "GET") && (!strcmp(c->path, "/") || !strcmp(c->path, "/app.js") || !strcmp(c->path, "/style.css"))) {
        /* Serving the static shell is not proof of a session: don't let an
         * unauthenticated GET keep the server alive. */
        if (sh && (!cfg->pin_required || auth_cookie_ok(cfg, sh->session_token, c->cookie) ||
                   (c->pin[0] && auth_pin_equals(c->pin, cfg->pin))))
            sh->last_activity = (int)time(NULL);
        if (!strcmp(c->path, "/")) send_csp(fd, 200, "text/html; charset=utf-8", fs_web_index, strlen(fs_web_index));
        else if (!strcmp(c->path, "/app.js")) http_response(fd, 200, "application/javascript; charset=utf-8", fs_web_app, strlen(fs_web_app), NULL);
        else http_response(fd, 200, "text/css; charset=utf-8", fs_web_style, strlen(fs_web_style), NULL);
        goto done;
    }
    if (strncmp(c->path, "/api/", 5)) {
        http_error(fd, 404, "Not found");
        goto done;
    }
    if (require_auth(fd, cfg, sh, c)) goto done;

    if (!strcmp(c->path, "/api/files")) {
        if (strcmp(c->method, "GET")) { http_error(fd, 405, "Method not allowed"); goto done; }
        if (handle_api_files(fd, cfg, sh, c) == 0) sh->last_activity = (int)time(NULL);
        goto done;
    }
    if (!strcmp(c->path, "/api/upload")) {
        if (strcmp(c->method, "POST")) { http_error(fd, 405, "Method not allowed"); goto done; }
        if (c->expect_continue) http_send_continue(fd);
        char pathbuf[FS_VPATH_MAX + 1];
        char *path_hint = NULL;
        int pq = query_find(c->query, "path", pathbuf, sizeof pathbuf);
        if (pq < 0) {
            http_error(fd, 400, "Invalid path");
            goto done;
        }
        if (pq == 1 && pathbuf[0]) path_hint = pathbuf;
        int overwrite = 0, given = 0;
        char ow[16];
        int oq = query_find(c->query, "overwrite", ow, sizeof ow);
        if (oq < 0) {
            http_error(fd, 400, "Invalid overwrite value");
            goto done;
        }
        if (oq == 1) {
            overwrite = !strcmp(ow, "1") || !strcasecmp(ow, "true") || !strcasecmp(ow, "yes") || !strcasecmp(ow, "on");
            given = 1;
        }
        /* A large upload may outlast the idle period; keep the timer alive
         * while its authenticated body streams in. */
        c->activity = touch_activity;
        c->activity_ctx = sh;
        sbuf out;
        int status = 0;
        char uerr[160] = "";
        if (multipart_upload(cfg, c, path_hint, overwrite, given, &out, &status, uerr, sizeof uerr)) {
            http_error(fd, status, uerr);
            goto done;
        }
        sh->last_activity = (int)time(NULL);
        refresh_library(cfg, sh);
        http_json(fd, 200, out.data ? out.data : "{}", NULL);
        sb_free(&out);
        goto done;
    }
    if (!strcmp(c->path, "/api/mkdir") || !strcmp(c->path, "/api/rename") || !strcmp(c->path, "/api/delete")) {
        if (strcmp(c->method, "POST")) { http_error(fd, 405, "Method not allowed"); goto done; }
        if (c->expect_continue) http_send_continue(fd);
        char *body = NULL;
        size_t len = 0;
        if (http_read_body(c, &body, &len, 16384, &st, err, sizeof err)) {
            http_error(fd, st, err);
            goto done;
        }
        fs_err fe = {0};
        int ok = 0;
        if (!strcmp(c->path, "/api/mkdir")) {
            char path[FS_VPATH_MAX + 1] = "";
            if (body_value(body, len, c->content_type, "path", path, sizeof path)) { http_error(fd, 400, "Missing path"); free(body); goto done; }
            ok = fs_mkdir(cfg, path, &fe) == 0;
        } else if (!strcmp(c->path, "/api/rename")) {
            char from[FS_VPATH_MAX + 1] = "", to[FS_VPATH_MAX + 1] = "";
            if (body_value(body, len, c->content_type, "from", from, sizeof from) ||
                body_value(body, len, c->content_type, "to", to, sizeof to)) {
                http_error(fd, 400, "Missing from or to");
                free(body);
                goto done;
            }
            int overwrite = 0;
            body_bool(body, len, c->content_type, "overwrite", &overwrite);
            ok = fs_rename(cfg, from, to, overwrite, &fe) == 0;
        } else {
            char path[FS_VPATH_MAX + 1] = "";
            if (body_value(body, len, c->content_type, "path", path, sizeof path)) { http_error(fd, 400, "Missing path"); free(body); goto done; }
            int recursive = 0, confirm = 0;
            body_bool(body, len, c->content_type, "recursive", &recursive);
            body_bool(body, len, c->content_type, "confirm", &confirm);
            ok = fs_delete(cfg, path, recursive, confirm, &fe) == 0;
        }
        free(body);
        if (!ok) {
            http_error(fd, fe.status, fe.msg);
            goto done;
        }
        sh->last_activity = (int)time(NULL);
        refresh_library(cfg, sh);
        http_json(fd, 200, "{\"ok\":true}", NULL);
        goto done;
    }
    http_error(fd, 404, "Not found");
done:
    free(c);
}

/* ---- lifetime ------------------------------------------------------------- */

static int make_listener(const fs_config *cfg, int *out_port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)cfg->port);
    if (!cfg->bind_addr[0] || !strcmp(cfg->bind_addr, "0.0.0.0")) sa.sin_addr.s_addr = htonl(INADDR_ANY);
    else if (inet_pton(AF_INET, cfg->bind_addr, &sa.sin_addr) != 1) { close(fd); return -1; }
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa)) { close(fd); return -1; }
    if (listen(fd, 16)) { close(fd); return -1; }
    socklen_t sl = sizeof sa;
    if (getsockname(fd, (struct sockaddr *)&sa, &sl)) { close(fd); return -1; }
    *out_port = ntohs(sa.sin_port);
    return fd;
}

static int make_control_listener(void) {
    mkdir(FS_RUNTIME_DIR, 0755);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(FS_SOCK_PATH) >= sizeof sa.sun_path) { close(fd); return -1; }
    snprintf(sa.sun_path, sizeof sa.sun_path, "%s", FS_SOCK_PATH);
    unlink(FS_SOCK_PATH);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa)) { close(fd); return -1; }
    chmod(FS_SOCK_PATH, 0600);
    if (listen(fd, 8)) { close(fd); unlink(FS_SOCK_PATH); return -1; }
    return fd;
}

int server_run(const fs_config *cfg) {
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    fs_shared *sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (sh == MAP_FAILED) return 1;
    memset(sh, 0, sizeof *sh);
    if (auth_generate_token(sh->session_token, sizeof sh->session_token)) {
        fprintf(stderr, "fileserver: cannot generate a session token\n");
        munmap(sh, sizeof *sh);
        return 1;
    }

    fs_cleanup_partials(cfg);
    refresh_library(cfg, sh);
    sh->last_activity = (int)time(NULL);

    int port = cfg->port;
    int lfd = make_listener(cfg, &port);
    if (lfd < 0) {
        fprintf(stderr, "fileserver: cannot listen on %s:%d: %s\n", cfg->bind_addr, cfg->port, strerror(errno));
        munmap(sh, sizeof *sh);
        return 1;
    }
    sh->port = port;
    int cfd = make_control_listener();
    if (cfd < 0) {
        fprintf(stderr, "fileserver: cannot listen on control socket %s: %s\n", FS_SOCK_PATH, strerror(errno));
        close(lfd);
        munmap(sh, sizeof *sh);
        return 1;
    }
    mkdir(FS_RUNTIME_DIR, 0755);
    FILE *pf = fopen(FS_PID_PATH, "w");
    if (pf) {
        fprintf(pf, "%ld\n", (long)getpid());
        fclose(pf);
    }

    pid_t *children = calloc(128, sizeof *children);
    int nchildren = 0;
    int max_children = children ? 128 : 0;

    while (!sh->stop && !sig_stop) {
        /* Reap finished children. */
        for (;;) {
            int st = 0;
            pid_t p = waitpid(-1, &st, WNOHANG);
            if (p <= 0) break;
            for (int i = 0; i < nchildren; i++)
                if (children[i] == p) { children[i] = children[--nchildren]; break; }
        }
        int now = (int)time(NULL);
        if (nchildren == 0 && now - sh->last_activity >= cfg->idle_s) break;

        struct pollfd pfd[2] = {{lfd, POLLIN, 0}, {cfd, POLLIN, 0}};
        int pr = poll(pfd, 2, 500);
        if (pr < 0 && errno != EINTR) break;
        if (pr <= 0) continue;
        if (pfd[1].revents & POLLIN) {
            int afd = accept(cfd, NULL, NULL);
            if (afd >= 0) {
                handle_control(afd, cfg, sh);
                close(afd);
            }
        }
        if (pfd[0].revents & POLLIN) {
            int afd = accept(lfd, NULL, NULL);
            if (afd < 0) continue;
            if (nchildren >= max_children) {
                http_error(afd, 500, "Server busy");
                close(afd);
                continue;
            }
            pid_t pid = fork();
            if (pid == 0) {
                signal(SIGTERM, SIG_DFL);
                signal(SIGINT, SIG_DFL);
                signal(SIGCHLD, SIG_DFL);
                close(lfd);
                close(cfd);
                handle_connection(afd, cfg, sh);
                close(afd);
                _exit(0);
            }
            if (pid < 0) {
                http_error(afd, 500, "Server busy");
                close(afd);
            } else {
                children[nchildren++] = pid;
            }
        }
    }

    sh->stop = 1;
    for (int i = 0; i < nchildren; i++) kill(children[i], SIGTERM);
    for (;;) {
        int st = 0;
        pid_t p = waitpid(-1, &st, 0);
        if (p <= 0) { if (errno == EINTR) continue; break; }
    }
    fs_cleanup_partials(cfg);
    unlink(FS_SOCK_PATH);
    unlink(FS_PID_PATH);
    close(lfd);
    close(cfd);
    free(children);
    munmap(sh, sizeof *sh);
    return 0;
}
