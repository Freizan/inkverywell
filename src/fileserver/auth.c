/* auth.c: constant-time PIN comparison and a random session token. */
#include "auth.h"
#include "util.h"
#include <string.h>

int auth_generate_token(char *out, size_t outn) {
    static const char hex[] = "0123456789abcdef";
    unsigned char raw[32];
    if (!out || outn < AUTH_TOKEN_HEX + 1) return -1;
    if (rand_bytes(raw, sizeof raw)) return -1;
    for (size_t i = 0; i < sizeof raw; i++) {
        out[i * 2] = hex[raw[i] >> 4];
        out[i * 2 + 1] = hex[raw[i] & 15];
    }
    out[AUTH_TOKEN_HEX] = 0;
    return 0;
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

int auth_cookie_ok(const fs_config *c, const char *token, const char *cookie) {
    if (!c->pin_required) return 1;
    if (!token || !*token || !cookie) return 0;
    const char *p = cookie;
    while (*p) {
        while (*p == ' ' || *p == ';' || *p == '\t') p++;
        if (!strncmp(p, "inkwell_session=", 16)) {
            char got[AUTH_TOKEN_HEX + 1];
            const char *v = p + 16;
            size_t n = 0;
            while (v[n] && v[n] != ';' && v[n] != ' ' && v[n] != '\t' && n < AUTH_TOKEN_HEX) {
                got[n] = v[n];
                n++;
            }
            got[n] = 0;
            return auth_pin_equals(got, token);
        }
        const char *semi = strchr(p, ';');
        if (!semi) break;
        p = semi + 1;
    }
    return 0;
}
