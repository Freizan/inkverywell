/* config.c: loads fileserver.conf and fileserver.pin from the userstore,
 * canonicalises and checks the exported roots, and writes small setting
 * changes without discarding comments in the rest of the file. */
#include "config.h"
#include "util.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void copy_str(char *dst, size_t n, const char *src) {
    if (!n) return;
    if (dst == src) return;
    snprintf(dst, n, "%s", src ? src : "");
}

void config_defaults(fs_config *c) {
    memset(c, 0, sizeof *c);
    c->port = 8080;
    c->idle_s = 600;
    c->max_upload_mb = 2048;
    c->max_files = 32;
    c->pin_required = 1;
    copy_str(c->bind_addr, sizeof c->bind_addr, FS_DEFAULT_BIND);
    copy_str(c->conf_path, sizeof c->conf_path, FS_CONF_PATH);
    copy_str(c->pin_path, sizeof c->pin_path, FS_PIN_PATH);
    c->nroots = 2;
    copy_str(c->roots[0].name, sizeof c->roots[0].name, "documents");
    copy_str(c->roots[0].path, sizeof c->roots[0].path, FS_DOCS_DIR);
    copy_str(c->roots[1].name, sizeof c->roots[1].name, "notes");
    copy_str(c->roots[1].path, sizeof c->roots[1].path, FS_NOTES_DIR);
}

int config_pin_valid(const char *pin) {
    if (!pin || strlen(pin) != 6) return 0;
    for (const char *p = pin; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    return 1;
}

static int within(const char *base, const char *path) {
    size_t n = strlen(base);
    while (n > 1 && base[n - 1] == '/') n--;
    if (strncmp(base, path, n)) return 0;
    return path[n] == '/' || path[n] == 0;
}

static int root_allowed(const char *path) {
    char real[PATH_MAX], base[PATH_MAX], prot[PATH_MAX];
    if (!realpath(FS_USERSTORE, base)) return 0;
    if (!realpath(FS_PROTECTED_DIR, prot)) {
        /* In a test overlay the protected directory may not exist yet; use
         * the configured spelling when realpath fails on it. */
        copy_str(prot, sizeof prot, FS_PROTECTED_DIR);
    }
    if (!realpath(path, real)) return 0;
    if (!within(base, real) || !strcmp(base, real)) return 0;
    if (within(prot, real)) return 0;
    return 1;
}

static int root_name_ok(const char *name) {
    size_t n = strlen(name);
    if (n < 1 || n >= 32) return 0;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) return 0;
    return 1;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static int load_conf(fs_config *c) {
    FILE *f = fopen(c->conf_path, "r");
    if (!f) return errno == ENOENT ? 0 : -1;
    char line[PATH_MAX + 64];
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (!*s || *s == '#') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq++ = 0;
        char *k = trim(s), *v = trim(eq);
        if (!strcmp(k, "port")) {
            long n = strtol(v, NULL, 10);
            if (n >= 0 && n <= 65535) c->port = (int)n;
        } else if (!strcmp(k, "idle_seconds")) {
            long n = strtol(v, NULL, 10);
            if (n >= 1 && n <= 86400) c->idle_s = (int)n;
        } else if (!strcmp(k, "idle_minutes")) {
            long n = strtol(v, NULL, 10);
            if (n >= 1 && n <= 1440) c->idle_s = (int)(n * 60);
        } else if (!strcmp(k, "max_upload_mb")) {
            long n = strtol(v, NULL, 10);
            if (n >= 1 && n <= FS_MAX_UPLOAD_MB) c->max_upload_mb = (int)n;
        } else if (!strcmp(k, "max_files")) {
            long n = strtol(v, NULL, 10);
            if (n >= 1 && n <= FS_MAX_FILES) c->max_files = (int)n;
        } else if (!strcmp(k, "pin_required")) {
            c->pin_required = !strcmp(v, "1") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcasecmp(v, "on");
        } else if (!strcmp(k, "bind") || !strcmp(k, "address")) {
            copy_str(c->bind_addr, sizeof c->bind_addr, v);
        } else if (!strncmp(k, "root.", 5)) {
            const char *name = k + 5;
            if (!root_name_ok(name) || v[0] != '/' || strlen(v) >= PATH_MAX) continue;
            int found = -1;
            for (int i = 0; i < c->nroots; i++)
                if (!strcmp(c->roots[i].name, name)) { found = i; break; }
            if (found < 0) {
                if (c->nroots >= FS_MAX_ROOTS) continue;
                found = c->nroots++;
                copy_str(c->roots[found].name, sizeof c->roots[found].name, name);
            }
            copy_str(c->roots[found].path, sizeof c->roots[found].path, v);
        }
    }
    fclose(f);
    return 0;
}

static void load_pin(fs_config *c) {
    FILE *f = fopen(c->pin_path, "r");
    c->pin[0] = 0;
    if (!f) return;
    char line[32];
    if (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (config_pin_valid(s)) copy_str(c->pin, sizeof c->pin, s);
    }
    fclose(f);
}

int config_load(fs_config *c) {
    config_defaults(c);
    if (load_conf(c)) return -1;
    load_pin(c);

    /* Make the default folders on first use, then canonicalise every root
     * and refuse anything outside the userstore or inside linux/. */
    for (int i = 0; i < c->nroots; i++) {
        if (access(c->roots[i].path, F_OK)) mkdir(c->roots[i].path, 0755);
        char real[PATH_MAX];
        if (!realpath(c->roots[i].path, real) || !root_allowed(c->roots[i].path)) {
            fprintf(stderr, "fileserver: root %s (%s) is not allowed\n", c->roots[i].name, c->roots[i].path);
            return -1;
        }
        copy_str(c->roots[i].path, sizeof c->roots[i].path, real);
    }
    if (c->nroots < 1) return -1;
    if (c->pin_required && !config_pin_valid(c->pin)) {
        if (config_ensure_pin(c)) return -1;
    }
    return 0;
}

int config_ensure_pin(fs_config *c) {
    if (config_pin_valid(c->pin)) return 0;
    unsigned char rnd[4];
    if (rand_bytes(rnd, sizeof rnd)) return -1;
    unsigned v = ((unsigned)rnd[0] << 24 | (unsigned)rnd[1] << 16 | (unsigned)rnd[2] << 8 | rnd[3]) % 1000000u;
    snprintf(c->pin, sizeof c->pin, "%06u", v);
    return config_set_pin(c, c->pin);
}

int config_set_pin(fs_config *c, const char *pin) {
    if (!config_pin_valid(pin)) return -1;
    char saved[FS_MAX_PIN];
    snprintf(saved, sizeof saved, "%s", pin);
    mkdir(FS_PERSIST_DIR, 0755);
    char tmp[PATH_MAX + 16];
    snprintf(tmp, sizeof tmp, "%s.new", c->pin_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    int bad = fprintf(f, "%s\n", saved) < 0 || fflush(f) || fsync(fileno(f));
    if (fclose(f) || bad || rename(tmp, c->pin_path)) {
        unlink(tmp);
        return -1;
    }
    chmod(c->pin_path, 0600);
    copy_str(c->pin, sizeof c->pin, saved);
    return 0;
}

/* Replaces key=value in place, or appends it, keeping the rest of the file. */
int config_write_key(const char *path, const char *key, const char *val) {
    sbuf out;
    sb_init(&out);
    FILE *f = fopen(path, "r");
    char line[PATH_MAX + 64];
    int replaced = 0;
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char *s = line;
            while (*s == ' ' || *s == '\t') s++;
            size_t kl = strlen(key);
            if (!replaced && !strncmp(s, key, kl) && s[kl] != '\n' && s[kl] != '\r') {
                char *p = s + kl;
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '=') {
                    sb_addf(&out, "%s=%s\n", key, val);
                    replaced = 1;
                    continue;
                }
            }
            sb_add(&out, line);
        }
        fclose(f);
    }
    if (!replaced) {
        if (out.len && out.data[out.len - 1] != '\n') sb_add(&out, "\n");
        sb_addf(&out, "%s=%s\n", key, val);
    }
    char tmp[PATH_MAX + 16];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    f = fopen(tmp, "w");
    if (!f) { sb_free(&out); return -1; }
    int bad = fwrite(out.data ? out.data : "", 1, out.len, f) != out.len || fflush(f) || fsync(fileno(f));
    sb_free(&out);
    if (fclose(f) || bad || rename(tmp, path)) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int config_set_pin_required(fs_config *c, int on) {
    if (on && !config_pin_valid(c->pin) && config_ensure_pin(c)) return -1;
    if (config_write_key(c->conf_path, "pin_required", on ? "1" : "0")) return -1;
    c->pin_required = on;
    return 0;
}
