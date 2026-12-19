/* multipart.c: a bounded-memory multipart/form-data parser. File data is
 * written straight to a hidden staging file in the destination folder;
 * only after the whole request has parsed are the files renamed into place. */
#include "multipart.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MP_BUFSZ 65536
#define MP_MAX_PART_HEADER 8192
#define MP_MAX_FIELD 2048

typedef struct {
    http_conn *c;
    unsigned char buf[MP_BUFSZ];
    size_t pos, len;
    int eof;
    int ioerr;
} mp_reader;

typedef struct {
    char tmp[64];
    char name[FS_NAME_MAX + 1];
    unsigned long long size;
} staged_file;

static void *mp_memmem(const void *hay, size_t hl, const void *needle, size_t nl) {
    if (!nl || hl < nl) return NULL;
    const unsigned char *h = hay, *n = needle;
    for (size_t i = 0; i + nl <= hl; i++)
        if (h[i] == n[0] && !memcmp(h + i, n, nl)) return (void *)(h + i);
    return NULL;
}

static int mp_refill(mp_reader *r) {
    if (r->eof) return 0;
    if (r->pos == r->len) r->pos = r->len = 0;
    else if (r->len == sizeof r->buf) {
        memmove(r->buf, r->buf + r->pos, r->len - r->pos);
        r->len -= r->pos;
        r->pos = 0;
    }
    if (r->len >= sizeof r->buf) return 0;
    ssize_t n = http_body_read(r->c, r->buf + r->len, sizeof r->buf - r->len);
    if (n < 0) {
        r->ioerr = 1;
        r->eof = 1;
        return -1;
    }
    if (n == 0) {
        r->eof = 1;
        return 0;
    }
    r->len += (size_t)n;
    return 1;
}

/* Ensures at least need bytes are buffered unless the body ended. Returns
 * available bytes, or -1 on socket error. */
static long mp_ensure(mp_reader *r, size_t need) {
    while (r->len - r->pos < need && !r->eof) {
        if (mp_refill(r) < 0) return -1;
    }
    return (long)(r->len - r->pos);
}

static void mp_fail(int *status, char *err, size_t errn, int st, const char *msg) {
    *status = st;
    if (err && errn) snprintf(err, errn, "%s", msg);
}

/* Extracts an attribute value from a Content-Disposition line. Matching is
 * ASCII case insensitive and starts on a parameter boundary, so filename=
 * is not mistaken for name=. */
static int attr_get(const char *line, const char *key, char *out, size_t outn) {
    size_t kl = strlen(key);
    for (const char *p = line; *p; p++) {
        if (p > line && p[-1] != ';' && p[-1] != ' ' && p[-1] != '\t') continue;
        if (strncasecmp(p, key, kl)) continue;
        const char *q = p + kl;
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '=') continue;
        q++;
        while (*q == ' ' || *q == '\t') q++;
        size_t o = 0;
        if (*q == '"') {
            q++;
            while (*q && *q != '"') {
                char ch = *q++;
                if (ch == '\\' && *q) ch = *q++;
                if (o + 1 < outn) out[o++] = ch;
            }
            if (*q == '"') q++;
        } else {
            while (*q && *q != ';' && *q != '\r' && *q != '\n') {
                if (o + 1 < outn) out[o++] = *q;
                q++;
            }
            while (o && (out[o - 1] == ' ' || out[o - 1] == '\t')) o--;
        }
        out[o] = 0;
        return 0;
    }
    return -1;
}

static const char *find_ci(const char *s, const char *needle) {
    size_t nl = strlen(needle);
    for (const char *p = s; *p; p++)
        if (!strncasecmp(p, needle, nl)) return p;
    return NULL;
}

static int boundary_from_ctype(const char *ct, char *out, size_t outn) {
    if (!ct || !mime_is(ct, "multipart/form-data")) return -1;
    const char *p = find_ci(ct, "boundary=");
    if (!p) return -1;
    p += 9;
    if (*p == '"') p++;
    size_t n = 0;
    while (*p && *p != ';' && *p != '"' && *p != '\r' && *p != '\n' && *p != ' ' && *p != '\t') {
        if (n + 1 >= outn || (unsigned char)*p < 0x20 || (unsigned char)*p == 0x7f) return -1;
        out[n++] = *p++;
    }
    out[n] = 0;
    return n ? 0 : -1;
}

/* Reads a part header block up to CRLFCRLF. */
static int mp_part_headers(mp_reader *r, char *hdr, size_t hdrn, int *status, char *err, size_t errn) {
    for (;;) {
        size_t avail = r->len - r->pos;
        if (avail >= 4) {
            unsigned char *p = mp_memmem(r->buf + r->pos, avail, "\r\n\r\n", 4);
            if (p) {
                size_t hlen = (size_t)(p - (r->buf + r->pos));
                if (hlen >= hdrn || hlen > MP_MAX_PART_HEADER) {
                    mp_fail(status, err, errn, 400, "Form part headers are too large");
                    return -1;
                }
                memcpy(hdr, r->buf + r->pos, hlen);
                hdr[hlen] = 0;
                r->pos += hlen + 4;
                return 0;
            }
        }
        if (avail > MP_MAX_PART_HEADER) {
            mp_fail(status, err, errn, 400, "Form part headers are too large");
            return -1;
        }
        if (r->eof) {
            mp_fail(status, err, errn, 400, "Malformed multipart body");
            return -1;
        }
        if (mp_refill(r) < 0) {
            mp_fail(status, err, errn, 400, "Connection closed during upload");
            return -1;
        }
    }
}

typedef struct {
    int fd;
    unsigned long long written;
    unsigned long long limit;
    sbuf *field;
    size_t field_max;
    int *status;
    char *err;
    size_t errn;
    int failed;
} part_sink;

static int sink_write(part_sink *s, const unsigned char *data, size_t len) {
    if (!len || s->failed) return 0;
    if (s->fd >= 0) {
        if (s->written + len > s->limit) {
            mp_fail(s->status, s->err, s->errn, 413, "File exceeds the upload size limit");
            s->failed = 1;
            return -1;
        }
        size_t off = 0;
        while (off < len) {
            ssize_t n = write(s->fd, data + off, len - off);
            if (n < 0) {
                if (errno == EINTR) continue;
                int en = errno;
                mp_fail(s->status, s->err, s->errn, en == ENOSPC ? 507 : 500,
                        en == ENOSPC ? "Not enough space on the Kindle" : "Could not write file");
                s->failed = 1;
                return -1;
            }
            off += (size_t)n;
        }
        s->written += len;
    } else if (s->field) {
        if (s->field->len + len > s->field_max) {
            mp_fail(s->status, s->err, s->errn, 400, "Form field is too long");
            s->failed = 1;
            return -1;
        }
        if (sb_addn(s->field, (const char *)data, len)) {
            mp_fail(s->status, s->err, s->errn, 500, "Out of memory");
            s->failed = 1;
            return -1;
        }
    }
    return 0;
}

/* Streams one part body. Returns 1 for another part, 0 after the closing
 * boundary, -1 on error. */
static int mp_read_part(mp_reader *r, const char *delim, size_t dlen, part_sink *sink,
                        int *status, char *err, size_t errn) {
    for (;;) {
        long avail = mp_ensure(r, dlen);
        if (avail < 0) {
            mp_fail(status, err, errn, 400, "Connection closed during upload");
            return -1;
        }
        unsigned char *start = r->buf + r->pos;
        size_t have = (size_t)avail;
        if (have >= dlen) {
            unsigned char *hit = mp_memmem(start, have, delim, dlen);
            if (hit) {
                size_t off = (size_t)(hit - start);
                if (sink_write(sink, start, off)) return -1;
                r->pos += off + dlen;
                if (mp_ensure(r, 2) < 2) {
                    mp_fail(status, err, errn, 400, "Malformed multipart boundary");
                    return -1;
                }
                unsigned char a = r->buf[r->pos], b = r->buf[r->pos + 1];
                r->pos += 2;
                if (a == '\r' && b == '\n') return 1;
                if (a == '-' && b == '-') return 0;
                mp_fail(status, err, errn, 400, "Malformed multipart boundary");
                return -1;
            }
        }
        if (r->eof) {
            mp_fail(status, err, errn, 400, "Malformed multipart body");
            return -1;
        }
        if (have >= dlen) {
            size_t safe = have - (dlen - 1);
            if (safe == 0) {
                if (mp_refill(r) < 0) {
                    mp_fail(status, err, errn, 400, "Connection closed during upload");
                    return -1;
                }
                continue;
            }
            if (sink_write(sink, start, safe)) return -1;
            r->pos += safe;
        } else {
            if (mp_refill(r) < 0) {
                mp_fail(status, err, errn, 400, "Connection closed during upload");
                return -1;
            }
        }
    }
}

static void discard_staged(int dirfd, staged_file *files, int n) {
    if (dirfd < 0) return;
    for (int i = 0; i < n; i++) fs_stage_discard(dirfd, files[i].tmp);
}

static const char *base_name(const char *name) {
    const char *slash = strrchr(name, '/');
    const char *bslash = strrchr(name, '\\');
    const char *p = slash > bslash ? slash : bslash;
    return p ? p + 1 : name;
}

int multipart_upload(const fs_config *cfg, http_conn *c, const char *path_hint, int overwrite_hint,
                     int overwrite_given, sbuf *out_json, int *status, char *err, size_t errn) {
    *status = 400;
    if (err && errn) err[0] = 0;
    if (!c->has_length || c->body_remaining <= 0) {
        mp_fail(status, err, errn, 411, "Length required");
        return -1;
    }
    /* FAT32 cannot hold a file of 4 GiB or more, no matter what the config says. */
    const unsigned long long fat32_max = 4294967295ULL;
    unsigned long long per_file_limit = (unsigned long long)cfg->max_upload_mb * 1024ULL * 1024ULL;
    if (per_file_limit > fat32_max) per_file_limit = fat32_max;
    unsigned long long max_total_u = per_file_limit * (unsigned long long)cfg->max_files + 1048576ULL;
    if (max_total_u > 0x7fffffffffffffffULL) max_total_u = 0x7fffffffffffffffULL;
    long long max_total = (long long)max_total_u;
    if (c->body_remaining > max_total) {
        mp_fail(status, err, errn, 413, "Upload is too large");
        return -1;
    }
    char boundary[72];
    if (boundary_from_ctype(c->content_type, boundary, sizeof boundary)) {
        mp_fail(status, err, errn, 415, "Expected multipart/form-data");
        return -1;
    }
    char delim[80];
    snprintf(delim, sizeof delim, "\r\n--%s", boundary);
    size_t dlen = strlen(delim);

    mp_reader *r = calloc(1, sizeof *r);
    if (!r) { mp_fail(status, err, errn, 500, "Out of memory"); return -1; }
    r->c = c;

    char first[80];
    snprintf(first, sizeof first, "--%s", boundary);
    size_t flen = strlen(first);

    /* Find the first boundary, tolerating a preamble line. */
    for (;;) {
        long avail = mp_ensure(r, flen);
        if (avail < 0) { free(r); mp_fail(status, err, errn, 400, "Connection closed during upload"); return -1; }
        unsigned char *hit = avail >= (long)flen ? mp_memmem(r->buf + r->pos, (size_t)avail, first, flen) : NULL;
        if (hit) {
            r->pos += (size_t)(hit - (r->buf + r->pos)) + flen;
            break;
        }
        if (r->eof || avail > 8192) {
            free(r);
            mp_fail(status, err, errn, 400, "Malformed multipart body");
            return -1;
        }
        if ((size_t)avail >= flen) {
            size_t safe = (size_t)avail - (flen - 1);
            r->pos += safe;
        }
        if (mp_refill(r) < 0) { free(r); mp_fail(status, err, errn, 400, "Connection closed during upload"); return -1; }
    }

    /* After the first boundary must come CRLF (a part) or -- (no parts). */
    if (mp_ensure(r, 2) < 2) { free(r); mp_fail(status, err, errn, 400, "Malformed multipart body"); return -1; }
    int more;
    if (r->buf[r->pos] == '\r' && r->buf[r->pos + 1] == '\n') { r->pos += 2; more = 1; }
    else if (r->buf[r->pos] == '-' && r->buf[r->pos + 1] == '-') { r->pos += 2; more = 0; }
    else { free(r); mp_fail(status, err, errn, 400, "Malformed multipart body"); return -1; }

    int dirfd = -1;
    char dir_norm[FS_VPATH_MAX + 1] = "";
    char target_input[FS_VPATH_MAX + 1] = "";
    char path_field[FS_VPATH_MAX + 1] = "";
    int path_field_seen = 0;
    int overwrite_field = 0;
    char *hdr = malloc(MP_MAX_PART_HEADER + 1);
    staged_file files[FS_MAX_FILES];
    int nfiles = 0;
    int failed = 0;

    if (!hdr) {
        free(r);
        mp_fail(status, err, errn, 500, "Out of memory");
        return -1;
    }

    while (more && !failed) {
        if (mp_part_headers(r, hdr, MP_MAX_PART_HEADER + 1, status, err, errn)) { failed = 1; break; }
        char *disp = NULL;
        char *line = hdr;
        while (line && *line) {
            char *nl = strstr(line, "\r\n");
            if (nl) *nl = 0;
            if (!strncasecmp(line, "Content-Disposition:", 20)) { disp = line + 20; break; }
            line = nl ? nl + 2 : NULL;
        }
        char field_name[128] = "", filename[512] = "", filename_star[512] = "";
        if (!disp || attr_get(disp, "name", field_name, sizeof field_name)) {
            mp_fail(status, err, errn, 400, "Malformed form part");
            failed = 1;
            break;
        }
        int has_file = attr_get(disp, "filename", filename, sizeof filename) == 0;
        int has_star = attr_get(disp, "filename*", filename_star, sizeof filename_star) == 0 && filename_star[0];
        int is_file = has_file || has_star;
        if (has_star) {
            char *p = strstr(filename_star, "''");
            if (p) {
                char decoded[512];
                if (!url_decode(p + 2, decoded, sizeof decoded, 0)) snprintf(filename, sizeof filename, "%s", decoded);
            }
        }

        if (is_file) {
            const char *clean = base_name(filename);
            if (!*clean) {
                part_sink skip = {.fd = -1, .status = status, .err = err, .errn = errn};
                int rnext = mp_read_part(r, delim, dlen, &skip, status, err, errn);
                if (rnext < 0 || skip.failed) { failed = 1; break; }
                more = rnext;
                continue;
            }
            if (!fs_name_valid(clean)) {
                mp_fail(status, err, errn, 400, "Invalid file name");
                failed = 1;
                break;
            }
            if (dirfd < 0) {
                const char *want = (path_hint && *path_hint) ? path_hint : (path_field_seen ? path_field : "documents");
                fs_err fe = {0};
                if (fs_open_dir(cfg, want, &dirfd, dir_norm, sizeof dir_norm, &fe)) {
                    mp_fail(status, err, errn, fe.status, fe.msg);
                    failed = 1;
                    break;
                }
                long long available = fs_available_bytes(dirfd);
                if (available >= 0 && c->body_remaining > available) {
                    mp_fail(status, err, errn, 507, "Not enough space on the Kindle");
                    failed = 1;
                    break;
                }
                snprintf(target_input, sizeof target_input, "%s", want);
            }
            if (nfiles >= cfg->max_files) {
                mp_fail(status, err, errn, 413, "Too many files in one upload");
                failed = 1;
                break;
            }
            char tmp[64] = "";
            int fd = -1;
            fs_err fe = {0};
            if (fs_stage_create(dirfd, tmp, sizeof tmp, &fd, &fe)) {
                mp_fail(status, err, errn, fe.status, fe.msg);
                failed = 1;
                break;
            }
            part_sink sink = {.fd = fd, .written = 0, .limit = per_file_limit,
                              .status = status, .err = err, .errn = errn};
            int rnext = mp_read_part(r, delim, dlen, &sink, status, err, errn);
            int bad = rnext < 0 || sink.failed;
            if (!bad && fsync(fd)) {
                mp_fail(status, err, errn, 500, "Could not save file");
                bad = 1;
            }
            close(fd);
            if (bad) {
                fs_stage_discard(dirfd, tmp);
                failed = 1;
                break;
            }
            staged_file *sf = &files[nfiles++];
            snprintf(sf->tmp, sizeof sf->tmp, "%s", tmp);
            snprintf(sf->name, sizeof sf->name, "%s", clean);
            sf->size = sink.written;
            more = rnext;
        } else if (!strcmp(field_name, "path")) {
            sbuf val;
            sb_init(&val);
            part_sink sink = {.fd = -1, .field = &val, .field_max = FS_VPATH_MAX, .status = status, .err = err, .errn = errn};
            int rnext = mp_read_part(r, delim, dlen, &sink, status, err, errn);
            if (rnext < 0 || sink.failed) { sb_free(&val); failed = 1; break; }
            if (dirfd >= 0 && strcmp(val.data ? val.data : "", target_input)) {
                sb_free(&val);
                mp_fail(status, err, errn, 400, "The path field must come before files");
                failed = 1;
                break;
            }
            snprintf(path_field, sizeof path_field, "%s", val.data ? val.data : "");
            path_field_seen = 1;
            sb_free(&val);
            more = rnext;
        } else if (!strcmp(field_name, "overwrite")) {
            sbuf val;
            sb_init(&val);
            part_sink sink = {.fd = -1, .field = &val, .field_max = 16, .status = status, .err = err, .errn = errn};
            int rnext = mp_read_part(r, delim, dlen, &sink, status, err, errn);
            if (rnext < 0 || sink.failed) { sb_free(&val); failed = 1; break; }
            const char *v = val.data ? val.data : "";
            overwrite_field = !strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on");
            sb_free(&val);
            more = rnext;
        } else {
            part_sink skip = {.fd = -1, .status = status, .err = err, .errn = errn};
            int rnext = mp_read_part(r, delim, dlen, &skip, status, err, errn);
            if (rnext < 0 || skip.failed) { failed = 1; break; }
            more = rnext;
        }
    }
    free(hdr);

    if (failed) {
        discard_staged(dirfd, files, nfiles);
        if (dirfd >= 0) close(dirfd);
        free(r);
        return -1;
    }
    if (nfiles == 0) {
        if (dirfd >= 0) close(dirfd);
        free(r);
        mp_fail(status, err, errn, 400, "No files were selected");
        return -1;
    }
    int overwrite = overwrite_given ? overwrite_hint : overwrite_field;
    sb_init(out_json);
    sb_add(out_json, "{\"uploaded\":[");
    for (int i = 0; i < nfiles; i++) {
        char final[FS_NAME_MAX + 1];
        fs_err fe = {0};
        if (fs_commit_upload(dirfd, files[i].tmp, files[i].name, overwrite, final, sizeof final, &fe)) {
            discard_staged(dirfd, files + i + 1, nfiles - i - 1);
            close(dirfd);
            free(r);
            sb_free(out_json);
            mp_fail(status, err, errn, fe.status, fe.msg);
            return -1;
        }
        if (i) sb_add(out_json, ",");
        sb_add(out_json, "{\"name\":");
        sb_add_json_string(out_json, final);
        sb_addf(out_json, ",\"size\":%llu}", files[i].size);
    }
    sb_add(out_json, "],\"path\":");
    sb_add_json_string(out_json, dir_norm);
    sb_add(out_json, "}");
    close(dirfd);
    free(r);
    *status = 200;
    return 0;
}
