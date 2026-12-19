/* config.h: persistent fileserver settings, compiled paths and the allowed
 * userstore roots. Defaults can be overridden at build time so host tests
 * run against a scratch directory. */
#ifndef FILESERVER_CONFIG_H
#define FILESERVER_CONFIG_H
#include <limits.h>

#ifndef FS_RUNTIME_DIR
#define FS_RUNTIME_DIR "/run/own"
#endif
#ifndef FS_PERSIST_DIR
#define FS_PERSIST_DIR "/mnt/us/linux"
#endif
#ifndef FS_USERSTORE
#define FS_USERSTORE "/mnt/us"
#endif
#ifndef FS_PROTECTED_DIR
#define FS_PROTECTED_DIR "/mnt/us/linux"
#endif
#ifndef FS_DOCS_DIR
#define FS_DOCS_DIR "/mnt/us/documents"
#endif
#ifndef FS_NOTES_DIR
#define FS_NOTES_DIR "/mnt/us/notes"
#endif
#ifndef FS_DEFAULT_BIND
#define FS_DEFAULT_BIND "0.0.0.0"
#endif
#define FS_CONF_PATH FS_PERSIST_DIR "/fileserver.conf"
#define FS_PIN_PATH FS_PERSIST_DIR "/fileserver.pin"
#define FS_PID_PATH FS_RUNTIME_DIR "/fileserver.pid"
#define FS_SOCK_PATH FS_RUNTIME_DIR "/fileserver.sock"

#define FS_MAX_ROOTS 8
#define FS_MAX_PIN 8
#define FS_MAX_UPLOAD_MB 4096
#define FS_MAX_FILES 64

typedef struct {
    char name[32];
    char path[PATH_MAX];
} fs_root;

typedef struct {
    int port;            /* 0 asks the kernel for a free port (tests) */
    int idle_s;          /* HTTP inactivity before self shutdown */
    int max_upload_mb;   /* per file */
    int max_files;       /* per upload request */
    int pin_required;
    char bind_addr[64];
    char pin[FS_MAX_PIN];
    fs_root roots[FS_MAX_ROOTS];
    int nroots;
    char conf_path[PATH_MAX];
    char pin_path[PATH_MAX];
} fs_config;

void config_defaults(fs_config *c);
int config_load(fs_config *c);
int config_pin_valid(const char *pin);
int config_ensure_pin(fs_config *c);
int config_set_pin(fs_config *c, const char *pin);
int config_set_pin_required(fs_config *c, int on);
int config_write_key(const char *path, const char *key, const char *val);

#endif
