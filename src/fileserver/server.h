/* server.h: the fileserver HTTP loop and the shared state inherited by
 * short-lived request children. */
#ifndef FILESERVER_SERVER_H
#define FILESERVER_SERVER_H
#include "config.h"

typedef struct {
    volatile int last_activity;
    volatile int port;
    volatile int stop;
    volatile int library_files;
    volatile long long library_bytes;
    volatile int library_scanned_at;
    char nonce[24];
} fs_shared;

int server_run(const fs_config *cfg);

#endif
