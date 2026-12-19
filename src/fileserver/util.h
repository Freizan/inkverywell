/* util.h: small helpers shared by the fileserver daemon and its host tests. */
#ifndef FILESERVER_UTIL_H
#define FILESERVER_UTIL_H
#include <stddef.h>
#include <stdint.h>

typedef struct { char *data; size_t len, cap; } sbuf;

int sb_init(sbuf *b);
void sb_free(sbuf *b);
int sb_add(sbuf *b, const char *s);
int sb_addn(sbuf *b, const char *s, size_t n);
int sb_addf(sbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int sb_add_json_string(sbuf *b, const char *s);

int rand_bytes(void *buf, size_t n);
int url_decode(const char *in, char *out, size_t outn, int plus_space);
int form_get(const char *body, const char *key, char *out, size_t outn);
int json_get_string(const char *body, const char *key, char *out, size_t outn);
int json_get_bool(const char *body, const char *key, int *out);
int json_get_ll(const char *body, const char *key, long long *out);
int split_ci(const char *haystack, const char *needle);
int mime_is(const char *value, const char *type);
int http_token_has(const char *value, const char *token);

#endif
