/* Deterministic corpus + optional libFuzzer harness for the fileserver's
 * parsers: HTTP requests, multipart uploads, JSON, URL decoding and virtual
 * path splitting. Built normally by fuzz_fileserver.sh (check.sh test) and
 * with -fsanitize=fuzzer by tools/check.sh fuzz. */
#include "config.h"
#include "fsops.h"
#include "http.h"
#include "multipart.h"
#include "util.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static fs_config cfg;

static void init_cfg(void) {
    static int ready;
    if (ready) return;
    ready = 1;
    char root[] = "/tmp/inkwell-fuzz-XXXXXX";
    if (!mkdtemp(root)) return;
    memset(&cfg, 0, sizeof cfg);
    cfg.nroots = 2;
    snprintf(cfg.roots[0].name, sizeof cfg.roots[0].name, "documents");
    snprintf(cfg.roots[0].path, sizeof cfg.roots[0].path, "%s/documents", root);
    snprintf(cfg.roots[1].name, sizeof cfg.roots[1].name, "notes");
    snprintf(cfg.roots[1].path, sizeof cfg.roots[1].path, "%s/notes", root);
    mkdir(cfg.roots[0].path, 0700);
    mkdir(cfg.roots[1].path, 0700);
    mkdir("/tmp/inkwell-fuzz-run", 0700);
    cfg.max_upload_mb = 1;
    cfg.max_files = 4;
    cfg.idle_s = 60;
    cfg.pin_required = 0;
    snprintf(cfg.bind_addr, sizeof cfg.bind_addr, "127.0.0.1");
}

static void test_json(const char *s) {
    char out[64];
    int b = 0;
    long long n = 0;
    json_get_string(s, "a", out, sizeof out);
    json_get_string(s, "name", out, sizeof out);
    json_get_bool(s, "b", &b);
    json_get_ll(s, "n", &n);
}

static void test_util(const char *s) {
    char out[128];
    url_decode(s, out, sizeof out, 1);
    url_decode(s, out, sizeof out, 0);
    form_get(s, "path", out, sizeof out);
    query_find(s, "path", out, sizeof out);
}

static void test_path(const char *s) {
    char work[FS_VPATH_MAX + 1], *comp[64];
    int ri = -1, nc = 0;
    split_vpath(&cfg, s, &ri, work, sizeof work, comp, &nc);
}

static void test_http(const void *data, size_t len) {
    http_conn *c = calloc(1, sizeof *c);
    if (!c) return;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
        if (len) send(sv[1], data, len, MSG_NOSIGNAL);
        shutdown(sv[1], SHUT_WR);
        c->fd = sv[0];
        int status = 0;
        char err[160];
        http_read_request(c, &status, err, sizeof err);
        close(sv[0]);
        close(sv[1]);
    }
    free(c);
}

static void test_multipart(const char *body, size_t len, const char *ctype) {
    http_conn *c = calloc(1, sizeof *c);
    if (!c) return;
    if (len >= sizeof c->buf) len = sizeof c->buf - 1;
    memcpy(c->buf, body, len);
    c->start = 0;
    c->end = len;
    c->has_length = 1;
    c->body_remaining = (long long)len;
    snprintf(c->content_type, sizeof c->content_type, "%s", ctype);
    sbuf out;
    int status = 0;
    char err[160];
    if (multipart_upload(&cfg, c, "documents", 0, 0, &out, &status, err, sizeof err) == 0)
        sb_free(&out);
    free(c);
}

#ifdef FUZZ_LIBFUZZER
static void test_all(const uint8_t *data, size_t size) {
    init_cfg();
    char buf[4096];
    size_t n = size < sizeof buf - 1 ? size : sizeof buf - 1;
    memcpy(buf, data, n);
    buf[n] = 0;
    test_json(buf);
    test_util(buf);
    test_path(buf);
    test_http(data, size < 8192 ? size : 8192);
    const char *ct = "multipart/form-data; boundary=----x";
    test_multipart(buf, n, ct);
    test_multipart(buf, n, "multipart/form-data-bogus; boundary=----x");
}
#endif

#ifdef FUZZ_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    test_all(data, size);
    return 0;
}
#else
static const char *const json_seeds[] = {
    "{\"a\":\"hello\",\"b\":true,\"n\":42}",
    "{\"a\":\"line\\n\\\"quoted\\\"\",\"b\":false,\"n\":-7}",
    "{\"a\":\"\\u00e9\\uD83D\\uDE00\"}",
    "{\"a\":", "{\"a\":\"unterminated", "{\"a\":\"\\x\"}", "{\"a\":\"\\u12\"}",
    "not json", "{\"a\":\"x\",\"a\":\"y\"}", "{\"a\":\"0123456789012345678901234567890123456789\"}",
};
static const char *const util_seeds[] = {
    "hello", "hello%20world", "%2e%2e%2f", "%zz", "a+b", "%00", "%", "%%%",
    "path=documents&overwrite=1", "path=%2e%2e%2flinux", "a=1&path=documents",
};
static const char *const path_seeds[] = {
    "documents", "documents/a/b", "documents/../linux", "documents//a",
    "documents/./a", "notes/a", "linux/x", "/mnt/us/linux", "documents\\a",
    "documents/\x01x",
};
static const char *const http_seeds[] = {
    "GET / HTTP/1.1\r\nHost: x\r\n\r\n",
    "GET /app.js HTTP/1.0\r\nCookie: inkwell_session=abc; x=y\r\n\r\n",
    "POST /api/login HTTP/1.1\r\nContent-Type: application/json\r\nContent-Length: 2\r\nExpect: 100-continue\r\n\r\n{}",
    "POST /api/upload HTTP/1.1\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
    "BAD\r\n\r\n", "GET / HTTP/9.9\r\n\r\n", "POST / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nx",
    "GET http://x HTTP/1.1\r\n\r\n", "GET /?a=%zz HTTP/1.1\r\n\r\n", "\0\0\0",
};
static const char *const multipart_seeds[] = {
    "------x\r\nContent-Disposition: form-data; name=\"path\"\r\n\r\ndocuments\r\n"
    "------x\r\nContent-Disposition: form-data; name=\"files\"; filename=\"a.txt\"\r\n\r\nhello\r\n------x--\r\n",
    "------x\r\nContent-Disposition: form-data; name=\"files\"; filename=\"../evil.txt\"\r\n\r\nx\r\n------x--\r\n",
    "------x\r\nContent-Disposition: form-data; name=\"files\"; filename=\"bad:name\"\r\n\r\nx\r\n------x--\r\n",
    "------x\r\nContent-Disposition: form-data; name=\"files\"; filename*=UTF-8''a%2Etxt\r\n\r\nx\r\n------x--\r\n",
    "------x\r\nBad-Header\r\n\r\nx\r\n------x--\r\n",
    "------x\r\nContent-Disposition: form-data; name=\"files\"; filename=\"a.txt\"\r\n\r\npartial",
    "garbage without boundary", "------x--\r\n",
    "------x\r\nContent-Disposition: form-data; name=\"path\"\r\n\r\ndocuments\r\n"
    "------x\r\nContent-Disposition: form-data; name=\"files\"; filename=\"b.txt\"\r\n\r\n"
    "0123456789012345678901234567890123456789012345678901234567890123456789\r\n------x--\r\n",
};

int main(void) {
    init_cfg();
    size_t i;
    for (i = 0; i < sizeof json_seeds / sizeof json_seeds[0]; i++) test_json(json_seeds[i]);
    for (i = 0; i < sizeof util_seeds / sizeof util_seeds[0]; i++) test_util(util_seeds[i]);
    for (i = 0; i < sizeof path_seeds / sizeof path_seeds[0]; i++) test_path(path_seeds[i]);
    for (i = 0; i < sizeof http_seeds / sizeof http_seeds[0]; i++)
        test_http((const uint8_t *)http_seeds[i], strlen(http_seeds[i]));
    for (i = 0; i < sizeof multipart_seeds / sizeof multipart_seeds[0]; i++)
        test_multipart(multipart_seeds[i], strlen(multipart_seeds[i]), "multipart/form-data; boundary=----x");
    test_multipart(multipart_seeds[0], strlen(multipart_seeds[0]), "multipart/form-data-bogus; boundary=----x");
    /* A long header corpus exercises the bounded header reader. */
    char big[12000];
    memset(big, 'A', sizeof big - 64);
    memcpy(big, "GET / HTTP/1.1\r\nX: ", 19);
    memcpy(big + sizeof big - 64, "\r\n\r\n", 4);
    test_http((const uint8_t *)big, sizeof big - 1);
    puts("PASS fileserver fuzz corpus");
    return 0;
}
#endif
