/* auth.h: short PIN authentication for the local web UI. A successful login
 * sets an HttpOnly cookie carrying a token derived from the PIN and the
 * daemon's boot nonce; API clients may also send X-Inkwell-Pin. */
#ifndef FILESERVER_AUTH_H
#define FILESERVER_AUTH_H
#include "config.h"
#include <stddef.h>

void auth_make_token(const fs_config *c, const char *nonce, char *out, size_t outn);
int auth_pin_equals(const char *a, const char *b);
int auth_cookie_ok(const fs_config *c, const char *cookie, const char *nonce);
int auth_request_ok(const fs_config *c, const char *cookie, const char *pin_header, const char *nonce);

#endif
