/* libscan.c: counts readable books in the documents root. */
#include "libscan.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

int libscan_supported(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    static const char *ext[] = {".pdf", ".epub", ".txt", ".mobi", ".fb2", ".cbz", ".cbt", ".xps"};
    for (int i = 0; i < 8; i++)
        if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

static void scan_dir(const char *dir, int depth, fs_library *out) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) && out->files < 400) {
        if (de->d_name[0] == '.') continue;
        char path[4096];
        if (snprintf(path, sizeof path, "%s/%s", dir, de->d_name) >= (int)sizeof path) continue;
        struct stat st;
        if (lstat(path, &st)) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            size_t l = strlen(de->d_name);
            if (depth < 2 && !(l > 4 && !strcmp(de->d_name + l - 4, ".sdr"))) scan_dir(path, depth + 1, out);
        } else if (S_ISREG(st.st_mode) && libscan_supported(de->d_name)) {
            out->files++;
            out->bytes += (long long)st.st_size;
        }
    }
    closedir(d);
}

void libscan_scan(const fs_config *c, fs_library *out) {
    memset(out, 0, sizeof *out);
    const char *docs = NULL;
    for (int i = 0; i < c->nroots; i++)
        if (!strcmp(c->roots[i].name, "documents") || !strcmp(c->roots[i].path, FS_DOCS_DIR)) { docs = c->roots[i].path; break; }
    if (!docs) {
        out->ready = 1;
        out->scanned_at = time(NULL);
        return;
    }
    scan_dir(docs, 0, out);
    out->ready = 1;
    out->scanned_at = time(NULL);
}
