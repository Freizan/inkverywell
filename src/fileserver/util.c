/* util.c: growable strings, JSON escaping, URL/form/JSON helpers, randomness. */
#include "util.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

int sb_init(sbuf *b) {
    b->data = NULL;
    b->len = b->cap = 0;
    return 0;
}

void sb_free(sbuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static int sb_reserve(sbuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return 0;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra + 1) cap *= 2;
    char *p = realloc(b->data, cap);
    if (!p) return -1;
    b->data = p;
    b->cap = cap;
    return 0;
}

int sb_addn(sbuf *b, const char *s, size_t n) {
    if (sb_reserve(b, n)) return -1;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = 0;
    return 0;
}

int sb_add(sbuf *b, const char *s) { return sb_addn(b, s, strlen(s)); }

int sb_addf(sbuf *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) { va_end(ap2); return -1; }
    if (sb_reserve(b, (size_t)n)) { va_end(ap2); return -1; }
    vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
    return 0;
}

int sb_add_json_string(sbuf *b, const char *s) {
    if (sb_add(b, "\"")) return -1;
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
        case '"': if (sb_add(b, "\\\"")) return -1; break;
        case '\\': if (sb_add(b, "\\\\")) return -1; break;
        case '\b': if (sb_add(b, "\\b")) return -1; break;
        case '\f': if (sb_add(b, "\\f")) return -1; break;
        case '\n': if (sb_add(b, "\\n")) return -1; break;
        case '\r': if (sb_add(b, "\\r")) return -1; break;
        case '\t': if (sb_add(b, "\\t")) return -1; break;
        default:
            if (*p < 0x20) {
                if (sb_addf(b, "\\u%04x", *p)) return -1;
            } else {
                char c = (char)*p;
                if (sb_addn(b, &c, 1)) return -1;
            }
        }
    }
    return sb_add(b, "\"");
}

int rand_bytes(void *buf, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    unsigned char *p = buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    return got == n ? 0 : -1;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int url_decode(const char *in, char *out, size_t outn, int plus_space) {
    size_t o = 0;
    for (const char *p = in; *p; p++) {
        int c;
        if (*p == '%') {
            int a = hexval((unsigned char)p[1]);
            int b = a < 0 ? -1 : hexval((unsigned char)p[2]);
            if (b < 0) return -1;
            c = (a << 4) | b;
            p += 2;
        } else if (*p == '+' && plus_space) {
            c = ' ';
        } else {
            c = (unsigned char)*p;
        }
        if (c == 0) return -1;
        if (o + 1 >= outn) return -1;
        out[o++] = (char)c;
    }
    out[o] = 0;
    return 0;
}

/* Finds key=value in an application/x-www-form-urlencoded body. */
int form_get(const char *body, const char *key, char *out, size_t outn) {
    if (!body) return -1;
    size_t kl = strlen(key);
    const char *p = body;
    while (*p) {
        const char *end = strchr(p, '&');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        const char *eq = memchr(p, '=', len);
        size_t name_len = eq ? (size_t)(eq - p) : len;
        if (name_len == kl && !strncmp(p, key, kl)) {
            char raw[4096];
            if (!eq) { if (outn) out[0] = 0; return 0; }
            size_t vlen = len - name_len - 1;
            if (vlen >= sizeof raw) return -1;
            memcpy(raw, eq + 1, vlen);
            raw[vlen] = 0;
            return url_decode(raw, out, outn, 1);
        }
        p += len;
        if (*p == '&') p++;
    }
    return -1;
}

/* Minimal JSON scanner for the API's flat objects. Returns the index just after
 * the value, or 0 when the key was not found. */
static const char *json_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *json_find(const char *body, const char *key) {
    if (!body) return NULL;
    size_t kl = strlen(key);
    const char *p = json_skip_ws(body);
    if (*p != '{') return NULL;
    p++;
    for (;;) {
        p = json_skip_ws(p);
        if (*p == '}') return NULL;
        if (*p != '"') return NULL;
        p++;
        const char *ks = p;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p += 2;
            else p++;
        }
        if (*p != '"') return NULL;
        size_t klen = (size_t)(p - ks);
        p = json_skip_ws(p + 1);
        if (*p != ':') return NULL;
        p = json_skip_ws(p + 1);
        if (klen == kl) {
            /* keys in our API are plain ASCII; compare the raw slice */
            int same = 1;
            for (size_t i = 0; i < kl; i++) if (ks[i] != key[i]) { same = 0; break; }
            if (same) return p;
        }
        /* skip this value */
        if (*p == '"') {
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p += 2; else p++; }
            if (*p) p++;
        } else {
            int depth = 0;
            while (*p) {
                if (*p == '{' || *p == '[') depth++;
                else if (*p == '}' || *p == ']') { if (depth == 0) break; depth--; }
                else if (*p == ',' && depth == 0) break;
                else if (*p == '"') {
                    p++;
                    while (*p && *p != '"') { if (*p == '\\' && p[1]) p += 2; else p++; }
                }
                p++;
            }
        }
        p = json_skip_ws(p);
        if (*p == ',') { p++; continue; }
        return NULL;
    }
}

static void utf8_put(char *out, size_t outn, size_t *o, unsigned cp) {
    if (cp < 0x80) { if (*o + 1 < outn) out[(*o)++] = (char)cp; }
    else if (cp < 0x800) {
        if (*o + 2 < outn) { out[(*o)++] = (char)(0xC0 | (cp >> 6)); out[(*o)++] = (char)(0x80 | (cp & 0x3F)); }
    } else if (cp < 0x10000) {
        if (*o + 3 < outn) {
            out[(*o)++] = (char)(0xE0 | (cp >> 12));
            out[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*o)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (*o + 4 < outn) {
        out[(*o)++] = (char)(0xF0 | (cp >> 18));
        out[(*o)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*o)++] = (char)(0x80 | (cp & 0x3F));
    }
}

int json_get_string(const char *body, const char *key, char *out, size_t outn) {
    const char *p = json_find(body, key);
    if (!p || *p != '"') return -1;
    p++;
    size_t o = 0;
    while (*p && *p != '"') {
        unsigned cp;
        if (*p == '\\') {
            p++;
            switch (*p) {
            case '"': cp = '"'; p++; break;
            case '\\': cp = '\\'; p++; break;
            case '/': cp = '/'; p++; break;
            case 'b': cp = '\b'; p++; break;
            case 'f': cp = '\f'; p++; break;
            case 'n': cp = '\n'; p++; break;
            case 'r': cp = '\r'; p++; break;
            case 't': cp = '\t'; p++; break;
            case 'u': {
                unsigned v = 0;
                for (int i = 0; i < 4; i++) {
                    int h = hexval((unsigned char)p[1 + i]);
                    if (h < 0) return -1;
                    v = (v << 4) | (unsigned)h;
                }
                p += 5;
                if (v >= 0xD800 && v <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = 0;
                    int ok = 1;
                    for (int i = 0; i < 4; i++) {
                        int h = hexval((unsigned char)p[2 + i]);
                        if (h < 0) { ok = 0; break; }
                        lo = (lo << 4) | (unsigned)h;
                    }
                    if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                        v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                cp = v;
                break;
            }
            default: return -1;
            }
        } else {
            cp = (unsigned char)*p++;
        }
        if (cp == 0) return -1;
        utf8_put(out, outn, &o, cp);
        if (o + 1 >= outn) return -1;
    }
    if (*p != '"') return -1;
    out[o] = 0;
    return 0;
}

int json_get_bool(const char *body, const char *key, int *out) {
    const char *p = json_find(body, key);
    if (!p) return -1;
    if (!strncmp(p, "true", 4)) { *out = 1; return 0; }
    if (!strncmp(p, "false", 5)) { *out = 0; return 0; }
    if (*p == '1' || *p == '0') { *out = *p == '1'; return 0; }
    return -1;
}

int json_get_ll(const char *body, const char *key, long long *out) {
    const char *p = json_find(body, key);
    if (!p) return -1;
    char *end = NULL;
    errno = 0;
    long long v = strtoll(p, &end, 10);
    if (end == p || errno) return -1;
    *out = v;
    return 0;
}

int split_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle) return 0;
    size_t nl = strlen(needle);
    if (!nl) return 1;
    for (const char *p = haystack; *p; p++)
        if (!strncasecmp(p, needle, nl)) return 1;
    return 0;
}

/* True when value starts with type as a whole MIME type, followed by optional
 * whitespace, the end of the string, or a parameter delimiter. */
int mime_is(const char *value, const char *type) {
    if (!value || !type) return 0;
    while (*value == ' ' || *value == '\t') value++;
    size_t n = strlen(type);
    if (!n || strncasecmp(value, type, n)) return 0;
    const char *p = value + n;
    while (*p == ' ' || *p == '\t') p++;
    return *p == 0 || *p == ';';
}

/* True when token appears as one whole comma-separated HTTP header token. */
int http_token_has(const char *value, const char *token) {
    if (!value || !token || !*token) return 0;
    size_t tl = strlen(token);
    const char *p = value;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        const char *start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
        if ((size_t)(p - start) == tl && !strncasecmp(start, token, tl)) return 1;
        while (*p && *p != ',') p++;
    }
    return 0;
}
