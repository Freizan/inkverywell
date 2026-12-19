/* server.h: the fileserver HTTP loop and the shared state inherited by
 * short-lived request children. */
#ifndef FILESERVER_SERVER_H
#define FILESERVER_SERVER_H
#include "config.h"

#define FS_SESSION_TOKEN_LEN 65

typedef struct {
    volatile int last_activity;
    volatile int port;
    volatile int stop;
    volatile int library_files;
    volatile long long library_bytes;
    volatile int library_scanned_at;
    /* Login throttling and the random session token, shared by all workers. */
    int auth_lock;
    int failed_logins;
    int lockout_until;
    int lockout_level;
    char session_token[FS_SESSION_TOKEN_LEN];
} fs_shared;

int server_run(const fs_config *cfg);

#endif
