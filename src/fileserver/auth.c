/* auth.c: constant-time PIN comparison and a simple session token. */
#include "auth.h"
#include "util.h"
#include <stdio.h>
#include <string.h>

static unsigned long long fnv1a(const char *s) {
    unsigned long long h = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
    }
    return h;
}

int auth_pin_equals(const char *a, const char *b) {
    if (!a || !b) return 0;
    size_t la = strlen(a), lb = strlen(b);
    unsigned diff = (la != lb);
    size_t n = la > lb ? la : lb;
    for (size_t i = 0; i < n; i++) {
        unsigned ca = i < la ? (unsigned char)a[i] : 0;
        unsigned cb = i < lb ? (unsigned char)b[i] : 0;
        diff |= ca ^ cb;
    }
    return diff == 0;
}

void auth_make_token(const fs_config *c, const char *nonce, char *out, size_t outn) {
    char seed[128];
    snprintf(seed, sizeof seed, "%s:%s:%s", nonce ? nonce : "", c->pin, c->conf_path);
    unsigned long long h = fnv1a(seed);
    snprintf(out, outn, "%016llx", h);
}

int auth_cookie_ok(const fs_config *c, const char *cookie, const char *nonce) {
    if (!cookie || !c->pin_required) return 1;
    char want[32];
    auth_make_token(c, nonce, want, sizeof want);
    const char *p = cookie;
    while (*p) {
        while (*p == ' ' || *p == ';' || *p == '\t') p++;
        if (!strncmp(p, "inkwell_session=", 16)) {
            char got[64];
            const char *v = p + 16;
            size_t n = 0;
            while (v[n] && v[n] != ';' && v[n] != ' ' && v[n] != '\t' && n + 1 < sizeof got) { got[n] = v[n]; n++; }
            got[n] = 0;
            return auth_pin_equals(got, want);
        }
        const char *semi = strchr(p, ';');
        if (!semi) break;
        p = semi + 1;
    }
    return 0;
}

int auth_request_ok(const fs_config *c, const char *cookie, const char *pin_header, const char *nonce) {
    if (!c->pin_required) return 1;
    if (pin_header && auth_pin_equals(pin_header, c->pin)) return 1;
    return auth_cookie_ok(c, cookie, nonce);
}
