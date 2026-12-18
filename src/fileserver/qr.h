/* qr.h: a small QR Code encoder (byte mode, error correction L, versions
 * 1 to 5) shared by the fileserver CLI and the native e-ink Files screen. */
#ifndef FILESERVER_QR_H
#define FILESERVER_QR_H
#define FS_QR_MAX 45

typedef struct {
    int version;
    int size;
    unsigned char module[FS_QR_MAX][FS_QR_MAX]; /* 1 = dark, no quiet zone */
} fs_qr;

int qr_encode(const char *text, fs_qr *out);
void qr_print_ascii(const fs_qr *q);

#endif
