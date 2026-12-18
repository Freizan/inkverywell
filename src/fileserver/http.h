/* http.h: a deliberately small HTTP/1.1 reader/writer for the fileserver.
 * One request per connection, Content-Length bodies only, bounded headers
 * and body buffering. */
#ifndef FILESERVER_HTTP_H
#define FILESERVER_HTTP_H
#include "util.h"
#include <stddef.h>
#include <sys/types.h>

#define HTTP_MAX_HEADER 32768

typedef struct {
    int fd;
    unsigned char buf[HTTP_MAX_HEADER];
    size_t start, end;
    long long body_remaining;
    int has_length;
    int expect_continue;
    char method[8];
    char target[2048];
    char path[512];
    char query[2048];
    char content_type[256];
    char cookie[1024];
    char pin[64];
    void (*activity)(void *);
    void *activity_ctx;
} http_conn;

/* Returns 0 with a request parsed, -1 on a clean disconnect before data,
 * or 1 after filling status/err for an error response. */
int http_read_request(http_conn *c, int *status, char *err, size_t errn);
ssize_t http_body_read(http_conn *c, void *buf, size_t n);
int http_read_body(http_conn *c, char **data, size_t *len, size_t max, int *status, char *err, size_t errn);

int http_send_all(int fd, const void *data, size_t len);
void http_send_continue(int fd);
void http_response(int fd, int status, const char *ctype, const void *body, size_t len, const char *extra);
void http_json(int fd, int status, const char *json, const char *extra);
void http_error(int fd, int status, const char *msg);

int query_find(const char *query, const char *key, char *out, size_t outn);
int query_get(const char *query, const char *key, char *out, size_t outn);

#endif
