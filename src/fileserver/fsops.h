/* fsops.h: all filesystem access of the web server goes through here.
 * Virtual paths are "documents/..." or "notes/..."; every component is
 * validated and opened with openat(O_NOFOLLOW), and uploads use a hidden
 * staging file renamed atomically after the whole request is accepted. */
#ifndef FILESERVER_FSOPS_H
#define FILESERVER_FSOPS_H
#include "config.h"
#include "util.h"
#include <sys/types.h>

#define FS_VPATH_MAX 1024
#define FS_NAME_MAX 200

typedef struct {
    int status;     /* HTTP status for failures */
    char msg[160];
} fs_err;

typedef struct {
    char path[FS_VPATH_MAX + 1];
    sbuf entries;
    long long free_bytes;
    long long total_bytes;
} fs_listing;

int fs_name_valid(const char *name);
void fs_fail(fs_err *e, int status, const char *msg);

int fs_list(const fs_config *c, const char *vpath, fs_listing *out, fs_err *err);
void fs_list_free(fs_listing *l);

int fs_mkdir(const fs_config *c, const char *vpath, fs_err *err);
int fs_rename(const fs_config *c, const char *from, const char *to, int overwrite, fs_err *err);
int fs_delete(const fs_config *c, const char *vpath, int recursive, int confirm, fs_err *err);

int split_vpath(const fs_config *c, const char *vpath, int *root_idx, char *work, size_t workn,
                char **comp, int *ncomp);
int fs_open_dir(const fs_config *c, const char *vpath, int *out_fd, char *norm, size_t normn, fs_err *err);
int fs_open_parent(const fs_config *c, const char *vpath, int *out_dirfd, char *out_name, size_t namen,
                   char *norm_parent, size_t normn, fs_err *err);

/* Usable bytes in the filesystem holding dirfd, after a FAT32 safety margin. */
long long fs_available_bytes(int dirfd);

int fs_stage_create(int dirfd, char *tmp_name, size_t namen, int *out_fd, fs_err *err);
int fs_stage_discard(int dirfd, const char *tmp_name);
int fs_commit_upload(int dirfd, const char *tmp_name, const char *filename, int overwrite,
                     char *final_name, size_t finaln, fs_err *err);

void fs_cleanup_partials(const fs_config *c);

#endif
