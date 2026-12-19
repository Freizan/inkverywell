/* sysutil.h: small system helpers shared by Inkwell's UI apps: reading and
 * writing small config values and looking up an interface's IPv4 address. */
#ifndef SYSUTIL_H
#define SYSUTIL_H
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static inline int read_int(const char *path) {
    FILE *f = fopen(path, "r");
    int v = -1;
    if (f) {
        if (fscanf(f, "%d", &v) != 1) v = -1;
        fclose(f);
    }
    return v;
}

static inline void read_str(const char *path, char *out, int n) {
    FILE *f = fopen(path, "r");
    out[0] = 0;
    if (f) {
        if (fgets(out, n, f)) out[strcspn(out, "\n")] = 0;
        fclose(f);
    }
}

static inline void write_int(const char *path, int v) {
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "%d\n", v);
        fclose(f);
    }
}

static inline int ip_of(const char *ifname, char *out) {
    struct ifreq r;
    int s = socket(AF_INET, SOCK_DGRAM, 0), ok = -1;
    memset(&r, 0, sizeof r);
    strncpy(r.ifr_name, ifname, IFNAMSIZ - 1);
    if (s >= 0 && ioctl(s, SIOCGIFADDR, &r) == 0) {
        snprintf(out, 16, "%s", inet_ntoa(((struct sockaddr_in *)&r.ifr_addr)->sin_addr));
        ok = 0;
    }
    if (s >= 0) close(s);
    return ok;
}

#endif
