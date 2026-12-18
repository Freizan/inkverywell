/* libscan.h: tiny scan of documents/ using the same rules as Books (depth 2,
 * 400 entries, same extensions), so the web page can show what the library
 * will find next time it is opened. There is no persistent index. */
#ifndef FILESERVER_LIBSCAN_H
#define FILESERVER_LIBSCAN_H
#include "config.h"

typedef struct {
    int files;
    long long bytes;
    long long scanned_at;
    int ready;
} fs_library;

int libscan_supported(const char *name);
void libscan_scan(const fs_config *c, fs_library *out);

#endif
