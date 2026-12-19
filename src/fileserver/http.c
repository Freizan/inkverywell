/* http.c: request parsing and response formatting. */
#include "http.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static const char *reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 415: return "Unsupported Media Type";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 507: return "Insufficient Storage";
    default: return "Error";
    }
}

int http_send_all(int fd, const void *data, size_t len) {
    const unsigned char *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int find_header_end(const unsigned char *b, size_t n, size_t *at) {
    for (size_t i = 0; i + 3 < n; i++)
        if (b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n') { *at = i + 4; return 1; }
    return 0;
}

static int fill(http_conn *c) {
    if (c->start > 0 && c->start == c->end) { c->start = c->end = 0; }
    if (c->end >= sizeof c->buf) {
        if (c->start > 0) {
            memmove(c->buf, c->buf + c->start, c->end - c->start);
            c->end -= c->start;
            c->start = 0;
        } else {
            return 0;
        }
    }
    for (;;) {
        ssize_t n = recv(c->fd, c->buf + c->end, sizeof c->buf - c->end, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return 0;
        c->end += (size_t)n;
        return 1;
    }
}

static char *trim_ws(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

int http_read_request(http_conn *c, int *status, char *err, size_t errn) {
    *status = 400;
    if (err && errn) err[0] = 0;
    size_t hdr_at = 0;
    for (;;) {
        size_t avail = c->end - c->start;
        if (find_header_end(c->buf + c->start, avail, &hdr_at)) break;
        if (avail >= sizeof c->buf - 1) {
            *status = 431;
            snprintf(err, errn, "Request headers are too large");
            return 1;
        }
        size_t before = c->end;
        int r = fill(c);
        if (r < 0) {
            if (c->start == c->end && before == 0) return -1;
            *status = 400;
            snprintf(err, errn, "Connection error");
            return 1;
        }
        if (r == 0) {
            if (c->end == c->start) return -1;
            *status = 400;
            snprintf(err, errn, "Incomplete request");
            return 1;
        }
    }
    size_t hlen = hdr_at;
    if (hlen >= HTTP_MAX_HEADER) {
        *status = 431;
        snprintf(err, errn, "Request headers are too large");
        return 1;
    }
    char hdr[HTTP_MAX_HEADER];
    memcpy(hdr, c->buf + c->start, hlen);
    hdr[hlen] = 0;
    c->start += hlen;

    char *line_end = strstr(hdr, "\r\n");
    if (line_end) *line_end = 0;
    char *sp1 = strchr(hdr, ' '), *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
    if (!sp1 || !sp2) {
        *status = 400;
        snprintf(err, errn, "Malformed request line");
        return 1;
    }
    *sp1 = *sp2 = 0;
    if (strlen(hdr) >= sizeof c->method || (strcmp(hdr, "GET") && strcmp(hdr, "POST"))) {
        *status = 405;
        snprintf(err, errn, "Method not allowed");
        return 1;
    }
    snprintf(c->method, sizeof c->method, "%s", hdr);
    if (strcmp(sp2 + 1, "HTTP/1.1") && strcmp(sp2 + 1, "HTTP/1.0")) {
        *status = 400;
        snprintf(err, errn, "Unsupported HTTP version");
        return 1;
    }
    if (sp2 + 1 - sp1 - 1 >= (long)sizeof c->target || strlen(sp1 + 1) >= sizeof c->target) {
        *status = 414;
        snprintf(err, errn, "Request target is too long");
        return 1;
    }
    snprintf(c->target, sizeof c->target, "%s", sp1 + 1);
    if (c->target[0] != '/') {
        *status = 400;
        snprintf(err, errn, "Invalid request target");
        return 1;
    }
    char *q = strchr(c->target, '?');
    if (q) {
        *q++ = 0;
        if (strlen(q) >= sizeof c->query) { *status = 414; snprintf(err, errn, "Query is too long"); return 1; }
        snprintf(c->query, sizeof c->query, "%s", q);
    }
    if (strlen(c->target) >= sizeof c->path) { *status = 414; snprintf(err, errn, "Request path is too long"); return 1; }
    snprintf(c->path, sizeof c->path, "%s", c->target);

    /* Parse headers. */
    long long content_length = -1;
    int chunked = 0;
    char *p = line_end ? line_end + 2 : hdr + hlen;
    char *end = hdr + hlen;
    while (p < end) {
        char *next = strstr(p, "\r\n");
        if (!next) next = end;
        char save = *next;
        *next = 0;
        char *colon = strchr(p, ':');
        if (colon) {
            *colon++ = 0;
            char *name = trim_ws(p), *val = trim_ws(colon);
            if (!strcasecmp(name, "content-length")) {
                if (!*val) { content_length = -1; break; }
                long long v = 0;
                int ok = 1;
                for (char *d = val; *d; d++) {
                    if (*d < '0' || *d > '9') { ok = 0; break; }
                    v = v * 10 + (*d - '0');
                    if (v > 0x7fffffffLL) { ok = 0; break; }
                }
                if (!ok || (content_length >= 0 && content_length != v)) { *status = 400; snprintf(err, errn, "Invalid Content-Length"); *next = save; return 1; }
                content_length = v;
            } else if (!strcasecmp(name, "content-type")) {
                snprintf(c->content_type, sizeof c->content_type, "%s", val);
            } else if (!strcasecmp(name, "cookie")) {
                size_t cur = strlen(c->cookie);
                if (cur + strlen(val) + 3 < sizeof c->cookie) {
                    if (cur) strcat(c->cookie, "; ");
                    strcat(c->cookie, val);
                }
            } else if (!strcasecmp(name, "x-inkwell-pin")) {
                snprintf(c->pin, sizeof c->pin, "%s", val);
            } else if (!strcasecmp(name, "transfer-encoding")) {
                chunked = 1;
            } else if (!strcasecmp(name, "expect")) {
                if (http_token_has(val, "100-continue")) c->expect_continue = 1;
            }
        }
        *next = save;
        if (!save) break;
        p = next + 2;
        if (p >= end) break;
    }
    if (chunked) { *status = 501; snprintf(err, errn, "Chunked uploads are not supported"); return 1; }
    c->has_length = content_length >= 0;
    c->body_remaining = content_length >= 0 ? content_length : 0;
    return 0;
}

ssize_t http_body_read(http_conn *c, void *buf, size_t n) {
    if (c->body_remaining <= 0 || n == 0) return 0;
    if ((long long)n > c->body_remaining) n = (size_t)c->body_remaining;
    size_t buffered = c->end - c->start;
    if (buffered) {
        size_t take = buffered < n ? buffered : n;
        memcpy(buf, c->buf + c->start, take);
        c->start += take;
        c->body_remaining -= (long long)take;
        if (c->activity) c->activity(c->activity_ctx);
        return (ssize_t)take;
    }
    for (;;) {
        ssize_t r = recv(c->fd, buf, n, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        c->body_remaining -= r;
        if (c->activity) c->activity(c->activity_ctx);
        return r;
    }
}

int http_read_body(http_conn *c, char **data, size_t *len, size_t max, int *status, char *err, size_t errn) {
    *data = NULL;
    *len = 0;
    if (!c->has_length) { *status = 411; snprintf(err, errn, "Length required"); return -1; }
    if (c->body_remaining > (long long)max) { *status = 413; snprintf(err, errn, "Request body is too large"); return -1; }
    size_t want = (size_t)c->body_remaining;
    char *b = malloc(want + 1);
    if (!b) { *status = 500; snprintf(err, errn, "Out of memory"); return -1; }
    size_t got = 0;
    while (got < want) {
        ssize_t r = http_body_read(c, b + got, want - got);
        if (r <= 0) {
            free(b);
            *status = 400;
            snprintf(err, errn, "Incomplete request body");
            return -1;
        }
        got += (size_t)r;
    }
    b[got] = 0;
    *data = b;
    *len = got;
    return 0;
}

/* Returns 1 when key is present and decoded into out, 0 when absent and -1
 * for a malformed escape or too-long value. */
int query_find(const char *query, const char *key, char *out, size_t outn) {
    if (!query) return 0;
    size_t kl = strlen(key);
    const char *p = query;
    while (*p) {
        const char *end = strchr(p, '&');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        const char *eq = memchr(p, '=', len);
        size_t nlen = eq ? (size_t)(eq - p) : len;
        if (nlen == kl && !strncmp(p, key, kl)) {
            if (!eq) { if (outn) out[0] = 0; return 1; }
            char raw[2048];
            size_t vlen = len - nlen - 1;
            if (vlen >= sizeof raw) return -1;
            memcpy(raw, eq + 1, vlen);
            raw[vlen] = 0;
            return url_decode(raw, out, outn, 1) ? -1 : 1;
        }
        p += len;
        if (*p == '&') p++;
    }
    return 0;
}

int query_get(const char *query, const char *key, char *out, size_t outn) {
    return query_find(query, key, out, outn) == 1 ? 0 : -1;
}

void http_send_continue(int fd) {
    http_send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);
}

void http_response(int fd, int status, const char *ctype, const void *body, size_t len, const char *extra) {
    char head[2048];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n"
                     "Cache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "X-Frame-Options: DENY\r\n"
                     "%s\r\n",
                     status, reason(status), ctype, len, extra ? extra : "");
    if (n < 0 || n >= (int)sizeof head) return;
    if (http_send_all(fd, head, (size_t)n)) return;
    if (len) http_send_all(fd, body, len);
}

void http_json(int fd, int status, const char *json, const char *extra) {
    http_response(fd, status, "application/json; charset=utf-8", json, strlen(json), extra);
}

void http_error(int fd, int status, const char *msg) {
    sbuf b;
    sb_init(&b);
    sb_add(&b, "{\"error\":");
    sb_add_json_string(&b, msg ? msg : reason(status));
    sb_add(&b, "}");
    http_json(fd, status, b.data ? b.data : "{\"error\":\"Error\"}", NULL);
    sb_free(&b);
}
