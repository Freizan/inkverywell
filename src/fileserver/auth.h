/* auth.h: constant-time PIN comparison and random session tokens for the
 * local web UI. A successful login sets an HttpOnly cookie carrying a random
 * token generated at server start; API clients may send X-Inkwell-Pin. */
#ifndef FILESERVER_AUTH_H
#define FILESERVER_AUTH_H
#include "config.h"
#include <stddef.h>

#define AUTH_TOKEN_HEX 64

int auth_generate_token(char *out, size_t outn);
int auth_pin_equals(const char *a, const char *b);
int auth_cookie_ok(const fs_config *c, const char *token, const char *cookie);

#endif
