/* fsops.c: safe path resolution, listing and mutations for the fileserver. */
#include "fsops.h"
#include "libscan.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

void fs_fail(fs_err *e, int status, const char *msg) {
    if (!e) return;
    e->status = status;
    snprintf(e->msg, sizeof e->msg, "%s", msg ? msg : "Error");
}

int fs_name_valid(const char *name) {
    if (!name) return 0;
    size_t n = strlen(name);
    if (n < 1 || n > FS_NAME_MAX) return 0;
    if (name[0] == '.' || name[0] == ' ' || name[n - 1] == '.' || name[n - 1] == ' ') return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 0x20 || ch == 0x7f) return 0;
        if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') return 0;
    }
    return 1;
}

/* Splits a virtual path into root index and components after the root.
 * Empty vpath is handled by callers (listing roots only). */
static int split_vpath(const fs_config *c, const char *vpath, int *root_idx, char *work, size_t workn,
                       char **comp, int *ncomp) {
    if (!vpath || !*vpath) return -1;
    size_t len = strlen(vpath);
    if (len > FS_VPATH_MAX) return -1;
    while (len > 0 && vpath[len - 1] == '/') len--;
    if (len == 0 || vpath[0] == '/') return -1;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)vpath[i];
        if (ch < 0x20 || ch == 0x7f || ch == '\\') return -1;
    }
    if (len + 1 > workn) return -1;
    memcpy(work, vpath, len);
    work[len] = 0;
    int ri = -1;
    char *parts[64];
    int np = 0;
    char *p = work;
    for (;;) {
        char *slash = strchr(p, '/');
        if (slash) *slash = 0;
        if (!*p) return -1;
        if (ri < 0) {
            for (int i = 0; i < c->nroots; i++)
                if (!strcmp(p, c->roots[i].name)) { ri = i; break; }
            if (ri < 0) return -1;
        } else {
            if (!fs_name_valid(p) || np >= 64) return -1;
            parts[np++] = p;
        }
        if (!slash) break;
        p = slash + 1;
    }
    *root_idx = ri;
    for (int i = 0; i < np; i++) comp[i] = parts[i];
    *ncomp = np;
    return 0;
}

static int open_root(const fs_config *c, int ri) {
    return open(c->roots[ri].path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
}

static int open_dir_at(const fs_config *c, const char *vpath, int *out_fd, char *norm, size_t normn, fs_err *err) {
    char work[FS_VPATH_MAX + 1], *comp[64];
    int ri = -1, nc = 0;
    if (split_vpath(c, vpath, &ri, work, sizeof work, comp, &nc)) {
        fs_fail(err, 400, "Invalid path");
        return -1;
    }
    int fd = open_root(c, ri);
    if (fd < 0) {
        fs_fail(err, errno == ENOENT ? 404 : 403, "Folder is not available");
        return -1;
    }
    for (int i = 0; i < nc; i++) {
        int next = openat(fd, comp[i], O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0) {
            int e = errno;
            close(fd);
            fs_fail(err, e == ENOENT || e == ENOTDIR || e == ELOOP ? 404 : 403, e == ENOTDIR ? "Not a folder" : "Folder not found");
            return -1;
        }
        close(fd);
        fd = next;
    }
    if (norm && normn) {
        sbuf b;
        sb_init(&b);
        sb_add(&b, c->roots[ri].name);
        for (int i = 0; i < nc; i++) { sb_add(&b, "/"); sb_add(&b, comp[i]); }
        snprintf(norm, normn, "%s", b.data ? b.data : "");
        sb_free(&b);
    }
    *out_fd = fd;
    return 0;
}

int fs_open_dir(const fs_config *c, const char *vpath, int *out_fd, char *norm, size_t normn, fs_err *err) {
    return open_dir_at(c, vpath, out_fd, norm, normn, err);
}

/* Opens the directory containing the last component. The final component is
 * returned in out_name. Paths naming a root itself are refused. */
int fs_open_parent(const fs_config *c, const char *vpath, int *out_dirfd, char *out_name, size_t namen,
                   char *norm_parent, size_t normn, fs_err *err) {
    char work[FS_VPATH_MAX + 1], *comp[64];
    int ri = -1, nc = 0;
    if (split_vpath(c, vpath, &ri, work, sizeof work, comp, &nc) || nc < 1) {
        fs_fail(err, 400, nc == 0 && ri >= 0 ? "Root folders cannot be changed" : "Invalid path");
        return -1;
    }
    int fd = open_root(c, ri);
    if (fd < 0) {
        fs_fail(err, 404, "Folder not found");
        return -1;
    }
    for (int i = 0; i < nc - 1; i++) {
        int next = openat(fd, comp[i], O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (next < 0) {
            int e = errno;
            close(fd);
            fs_fail(err, e == ENOENT || e == ENOTDIR || e == ELOOP ? 404 : 403, "Folder not found");
            return -1;
        }
        close(fd);
        fd = next;
    }
    if (namen <= strlen(comp[nc - 1])) {
        close(fd);
        fs_fail(err, 400, "Invalid path");
        return -1;
    }
    if (norm_parent && normn) {
        sbuf b;
        sb_init(&b);
        sb_add(&b, c->roots[ri].name);
        for (int i = 0; i < nc - 1; i++) { sb_add(&b, "/"); sb_add(&b, comp[i]); }
        snprintf(norm_parent, normn, "%s", b.data ? b.data : "");
        sb_free(&b);
    }
    snprintf(out_name, namen, "%s", comp[nc - 1]);
    *out_dirfd = fd;
    return 0;
}

static const char *fatal_of(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return NULL;
    return dot;
}

typedef struct {
    char name[FS_NAME_MAX + 1];
    int dir;
    unsigned long long size;
    long long mtime;
    int supported;
} fs_entry;

static int entry_cmp(const void *a, const void *b) {
    const fs_entry *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}

int fs_list(const fs_config *c, const char *vpath, fs_listing *out, fs_err *err) {
    memset(out, 0, sizeof *out);
    sb_init(&out->entries);
    if (!vpath) vpath = "";
    if (!*vpath) {
        /* Virtual root: the configured folders themselves. */
        sb_add(&out->entries, "");
        struct statvfs sv;
        if (statvfs(c->roots[0].path, &sv) == 0) {
            out->free_bytes = (long long)sv.f_bavail * (long long)sv.f_frsize;
            out->total_bytes = (long long)sv.f_blocks * (long long)sv.f_frsize;
        }
        for (int i = 0; i < c->nroots; i++) {
            if (i) sb_add(&out->entries, ",");
            sb_add(&out->entries, "{\"name\":");
            sb_add_json_string(&out->entries, c->roots[i].name);
            sb_add(&out->entries, ",\"type\":\"root\",\"size\":0,\"mtime\":0,\"ext\":\"\",\"supported\":false}");
        }
        out->path[0] = 0;
        return 0;
    }

    int fd = -1;
    char norm[FS_VPATH_MAX + 1];
    if (open_dir_at(c, vpath, &fd, norm, sizeof norm, err)) return -1;
    snprintf(out->path, sizeof out->path, "%s", norm);
    struct statvfs sv;
    if (fstatvfs(fd, &sv) == 0) {
        out->free_bytes = (long long)sv.f_bavail * (long long)sv.f_frsize;
        out->total_bytes = (long long)sv.f_blocks * (long long)sv.f_frsize;
    }
    DIR *d = fdopendir(fd);
    if (!d) {
        close(fd);
        fs_fail(err, 500, "Could not read folder");
        return -1;
    }
    fs_entry *ent = calloc(2048, sizeof *ent);
    int n = 0;
    if (!ent) {
        closedir(d);
        fs_fail(err, 500, "Out of memory");
        return -1;
    }
    struct dirent *de;
    while ((de = readdir(d)) && n < 2048) {
        if (!fs_name_valid(de->d_name)) continue; /* hides dot entries and staging files */
        struct stat st;
        if (fstatat(dirfd(d), de->d_name, &st, AT_SYMLINK_NOFOLLOW)) continue;
        int isdir = S_ISDIR(st.st_mode);
        if (!isdir && !S_ISREG(st.st_mode)) continue; /* never offer symlinks or devices */
        fs_entry *e = &ent[n];
        memcpy(e->name, de->d_name, strlen(de->d_name) + 1);
        e->dir = isdir;
        e->size = isdir ? 0 : (unsigned long long)st.st_size;
        e->mtime = (long long)st.st_mtime;
        e->supported = !isdir && libscan_supported(de->d_name);
        n++;
    }
    closedir(d);
    qsort(ent, (size_t)n, sizeof *ent, entry_cmp);
    sb_add(&out->entries, "");
    for (int i = 0; i < n; i++) {
        fs_entry *e = &ent[i];
        if (i) sb_add(&out->entries, ",");
        sb_add(&out->entries, "{\"name\":");
        sb_add_json_string(&out->entries, e->name);
        sb_addf(&out->entries, ",\"type\":\"%s\",\"size\":%llu,\"mtime\":%lld,\"ext\":",
                e->dir ? "dir" : "file", e->size, e->mtime);
        const char *dot = e->dir ? NULL : fatal_of(e->name);
        if (dot && dot != e->name) sb_add_json_string(&out->entries, dot);
        else sb_add(&out->entries, "\"\"");
        sb_addf(&out->entries, ",\"supported\":%s}", e->supported ? "true" : "false");
    }
    free(ent);
    return 0;
}

void fs_list_free(fs_listing *l) {
    sb_free(&l->entries);
}

int fs_mkdir(const fs_config *c, const char *vpath, fs_err *err) {
    int fd = -1;
    char name[FS_VPATH_MAX + 1];
    if (fs_open_parent(c, vpath, &fd, name, sizeof name, NULL, 0, err)) return -1;
    if (!fs_name_valid(name)) { close(fd); fs_fail(err, 400, "Invalid name"); return -1; }
    int r = mkdirat(fd, name, 0755);
    int e = errno;
    close(fd);
    if (r == 0) return 0;
    if (e == EEXIST) fs_fail(err, 409, "A folder or file with that name already exists");
    else if (e == ENOSPC) fs_fail(err, 507, "Not enough space");
    else fs_fail(err, 403, "Could not create folder");
    return -1;
}

int fs_rename(const fs_config *c, const char *from, const char *to, int overwrite, fs_err *err) {
    int ffd = -1, tfd = -1;
    char fname[FS_VPATH_MAX + 1], tname[FS_VPATH_MAX + 1];
    if (fs_open_parent(c, from, &ffd, fname, sizeof fname, NULL, 0, err)) return -1;
    if (fs_open_parent(c, to, &tfd, tname, sizeof tname, NULL, 0, err)) { close(ffd); return -1; }
    if (!fs_name_valid(fname) || !fs_name_valid(tname)) {
        close(ffd); close(tfd);
        fs_fail(err, 400, "Invalid name");
        return -1;
    }
    struct stat fs_st, ts_st;
    if (fstatat(ffd, fname, &fs_st, AT_SYMLINK_NOFOLLOW)) {
        int e = errno;
        close(ffd); close(tfd);
        fs_fail(err, e == ENOENT ? 404 : 403, "Item not found");
        return -1;
    }
    if (S_ISLNK(fs_st.st_mode)) {
        close(ffd); close(tfd);
        fs_fail(err, 403, "Symbolic links are not supported");
        return -1;
    }
    int has_dst = fstatat(tfd, tname, &ts_st, AT_SYMLINK_NOFOLLOW) == 0;
    if (has_dst) {
        if (ffd == tfd && !strcmp(fname, tname)) { close(ffd); close(tfd); return 0; }
        if (!overwrite) {
            close(ffd); close(tfd);
            fs_fail(err, 409, "A folder or file with that name already exists");
            return -1;
        }
        if (S_ISLNK(ts_st.st_mode)) {
            close(ffd); close(tfd);
            fs_fail(err, 403, "Cannot overwrite a symbolic link");
            return -1;
        }
        if (S_ISDIR(ts_st.st_mode) || S_ISDIR(fs_st.st_mode)) {
            close(ffd); close(tfd);
            fs_fail(err, 409, "Folders cannot be overwritten");
            return -1;
        }
    }
    if (renameat(ffd, fname, tfd, tname)) {
        int e = errno;
        close(ffd); close(tfd);
        if (e == ENOENT) fs_fail(err, 404, "Item not found");
        else if (e == EXDEV) fs_fail(err, 400, "Cannot move an item between roots");
        else if (e == EINVAL || e == EISDIR || e == ENOTEMPTY) fs_fail(err, 409, "Cannot move there");
        else fs_fail(err, 403, "Could not rename item");
        return -1;
    }
    close(ffd);
    close(tfd);
    return 0;
}

static int rm_rf_at(int pfd, const char *name) {
    struct stat st;
    if (fstatat(pfd, name, &st, AT_SYMLINK_NOFOLLOW)) return -1;
    if (!S_ISDIR(st.st_mode)) return unlinkat(pfd, name, 0);
    int fd = openat(pfd, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return -1; }
    int bad = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (rm_rf_at(dirfd(d), de->d_name)) { bad = 1; break; }
    }
    closedir(d);
    if (bad) return -1;
    return unlinkat(pfd, name, AT_REMOVEDIR);
}

int fs_delete(const fs_config *c, const char *vpath, int recursive, int confirm, fs_err *err) {
    int fd = -1;
    char name[FS_VPATH_MAX + 1];
    if (fs_open_parent(c, vpath, &fd, name, sizeof name, NULL, 0, err)) return -1;
    if (!fs_name_valid(name)) { close(fd); fs_fail(err, 400, "Invalid name"); return -1; }
    struct stat st;
    if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
        int e = errno;
        close(fd);
        fs_fail(err, e == ENOENT ? 404 : 403, "Item not found");
        return -1;
    }
    if (S_ISLNK(st.st_mode)) {
        close(fd);
        fs_fail(err, 403, "Symbolic links are not supported");
        return -1;
    }
    if (S_ISDIR(st.st_mode) && recursive && !confirm) {
        close(fd);
        fs_fail(err, 400, "Deleting a folder recursively needs confirmation");
        return -1;
    }
    int r;
    if (S_ISDIR(st.st_mode)) {
        if (recursive) r = rm_rf_at(fd, name);
        else {
            r = unlinkat(fd, name, AT_REMOVEDIR);
            if (r && errno == ENOTEMPTY) {
                close(fd);
                fs_fail(err, 409, "Folder is not empty");
                return -1;
            }
        }
    } else {
        r = unlinkat(fd, name, 0);
    }
    int e = errno;
    close(fd);
    if (r == 0) return 0;
    fs_fail(err, e == ENOENT ? 404 : e == ENOTEMPTY ? 409 : 403,
            e == ENOENT ? "Item not found" : e == ENOTEMPTY ? "Folder is not empty" : "Could not delete item");
    return -1;
}

long long fs_available_bytes(int dirfd) {
    struct statvfs sv;
    if (fstatvfs(dirfd, &sv)) return -1;
    long long free_b = (long long)sv.f_bavail * (long long)sv.f_frsize;
    if (free_b < 0) free_b = 0;
    /* FAT32 needs a little slack for directory entries and cluster rounding. */
    const long long margin = 512LL * 1024LL;
    long long usable = free_b > margin ? free_b - margin : 0;
#ifdef FILESERVER_TEST_HOOKS
    const char *cap = getenv("FILESERVER_TEST_USABLE_BYTES");
    if (cap && *cap) {
        long long v = atoll(cap);
        if (v >= 0 && v < usable) usable = v;
    }
#endif
    return usable;
}

int fs_stage_create(int dirfd, char *tmp_name, size_t namen, int *out_fd, fs_err *err) {
    unsigned char rnd[8];
    if (rand_bytes(rnd, sizeof rnd)) { fs_fail(err, 500, "Could not create temporary file"); return -1; }
    for (int tries = 0; tries < 8; tries++) {
        snprintf(tmp_name, namen, ".inkwell-part-%02x%02x%02x%02x%02x%02x%02x%02x",
                 rnd[0], rnd[1], rnd[2], rnd[3], rnd[4], rnd[5], rnd[6], rnd[7]);
        int fd = openat(dirfd, tmp_name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (fd >= 0) { *out_fd = fd; return 0; }
        if (errno != EEXIST) break;
        if (rand_bytes(rnd, sizeof rnd)) break;
    }
    fs_fail(err, 507, errno == ENOSPC ? "Not enough space" : "Could not create temporary file");
    return -1;
}

int fs_stage_discard(int dirfd, const char *tmp_name) {
    if (!tmp_name || !*tmp_name) return 0;
    return unlinkat(dirfd, tmp_name, 0);
}

static int make_candidate(int dirfd, const char *filename, int overwrite, char *out, size_t outn, fs_err *err) {
    struct stat st;
    int exists = fstatat(dirfd, filename, &st, AT_SYMLINK_NOFOLLOW) == 0;
    if (overwrite) {
        if (exists && S_ISDIR(st.st_mode)) { fs_fail(err, 409, "Cannot overwrite a folder"); return -1; }
        if (exists && S_ISLNK(st.st_mode)) { fs_fail(err, 403, "Cannot overwrite a symbolic link"); return -1; }
        snprintf(out, outn, "%s", filename);
        return 0;
    }
    if (!exists) { snprintf(out, outn, "%s", filename); return 0; }
    const char *dot = strrchr(filename, '.');
    if (dot == filename) dot = NULL;
    size_t base_len = dot ? (size_t)(dot - filename) : strlen(filename);
    const char *ext = dot ? dot : "";
    for (int n = 2; n <= 9999; n++) {
        char suffix[16];
        snprintf(suffix, sizeof suffix, " (%d)", n);
        if (base_len + strlen(suffix) + strlen(ext) > FS_NAME_MAX) continue;
        snprintf(out, outn, "%.*s%s%s", (int)base_len, filename, suffix, ext);
        if (fstatat(dirfd, out, &st, AT_SYMLINK_NOFOLLOW)) return 0;
    }
    fs_fail(err, 409, "Too many files with that name");
    return -1;
}

int fs_commit_upload(int dirfd, const char *tmp_name, const char *filename, int overwrite,
                     char *final_name, size_t finaln, fs_err *err) {
    if (!fs_name_valid(filename)) {
        fs_stage_discard(dirfd, tmp_name);
        fs_fail(err, 400, "Invalid file name");
        return -1;
    }
    int lock = open(FS_RUNTIME_DIR "/fileserver.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lock >= 0) flock(lock, LOCK_EX);
    char dest[FS_NAME_MAX + 1];
    int r = make_candidate(dirfd, filename, overwrite, dest, sizeof dest, err);
    if (r == 0 && renameat(dirfd, tmp_name, dirfd, dest)) {
        int e = errno;
        if (e == EISDIR) fs_fail(err, 409, "Cannot overwrite a folder");
        else if (e == ENOSPC) fs_fail(err, 507, "Not enough space");
        else fs_fail(err, 500, "Could not save file");
        r = -1;
    }
    if (r) fs_stage_discard(dirfd, tmp_name);
    if (r == 0 && final_name && finaln) snprintf(final_name, finaln, "%s", dest);
    if (lock >= 0) { flock(lock, LOCK_UN); close(lock); }
    return r;
}

static void sweep_dir(int dirfd, int depth) {
    int dupfd = dup(dirfd);
    if (dupfd < 0) return;
    DIR *d = fdopendir(dupfd);
    if (!d) { close(dupfd); return; }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (!strncmp(de->d_name, ".inkwell-part-", 14)) {
            struct stat st;
            if (!fstatat(dirfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode)) unlinkat(dirfd, de->d_name, 0);
            continue;
        }
        if (depth >= 4 || de->d_name[0] == '.') continue;
        int child = openat(dirfd, de->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (child >= 0) { sweep_dir(child, depth + 1); close(child); }
    }
    closedir(d);
}

void fs_cleanup_partials(const fs_config *c) {
    for (int i = 0; i < c->nroots; i++) {
        int fd = open_root(c, i);
        if (fd >= 0) { sweep_dir(fd, 0); close(fd); }
    }
}
