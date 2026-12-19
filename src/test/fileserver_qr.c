/* fileserver_qr: checks the native QR encoder's version selection, capacity
 * limit and one version-1 matrix verified with zbar. */
#include "qr.h"
#include <stdio.h>
#include <string.h>

static const char *const REF_V1[] = {
    "111111101000101111111",
    "100000101101001000001",
    "101110101111101011101",
    "101110101010101011101",
    "101110100111101011101",
    "100000101010101000001",
    "111111101010101111111",
    "000000000000000000000",
    "110011100000100101111",
    "001001000110111011100",
    "110110110000110011010",
    "001001010001100000000",
    "011000101001011111010",
    "000000001001100011110",
    "111111100111001111010",
    "100000101000011000000",
    "101110101100111111010",
    "101110100110111010111",
    "101110100010110111000",
    "100000101101100101000",
    "111111101111001011001",
};

static int expect_version(size_t len, int want_version, int want_size) {
    static const char pat[] = "http://192.168.1.23:8080/abcdefghijklmnopqrstuvwxyz/0123456789/ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    char text[128];
    for (size_t i = 0; i < len; i++) text[i] = pat[i % (sizeof pat - 1)];
    text[len] = 0;
    fs_qr q;
    if (qr_encode(text, &q)) {
        fprintf(stderr, "encode failed for length %zu\n", len);
        return 1;
    }
    if (q.version != want_version || q.size != want_size) {
        fprintf(stderr, "length %zu: got v%d size %d, wanted v%d size %d\n",
                len, q.version, q.size, want_version, want_size);
        return 1;
    }
    return 0;
}

int main(void) {
    int bad = 0;
    fs_qr q;
    if (qr_encode("http://a", &q) || q.version != 1 || q.size != 21) {
        fprintf(stderr, "reference QR header mismatch\n");
        return 1;
    }
    for (int y = 0; y < 21; y++)
        for (int x = 0; x < 21; x++)
            if (q.module[y][x] != (unsigned char)(REF_V1[y][x] == '1')) {
                fprintf(stderr, "reference QR differs at %d,%d\n", x, y);
                return 1;
            }
    /* Byte-mode capacities for error correction L: 17, 32, 53, 78, 106. */
    bad |= expect_version(17, 1, 21);
    bad |= expect_version(18, 2, 25);
    bad |= expect_version(32, 2, 25);
    bad |= expect_version(33, 3, 29);
    bad |= expect_version(53, 3, 29);
    bad |= expect_version(54, 4, 33);
    bad |= expect_version(78, 4, 33);
    bad |= expect_version(79, 5, 37);
    bad |= expect_version(106, 5, 37);
    char too_long[108];
    memset(too_long, 'a', 107);
    too_long[107] = 0;
    if (qr_encode(too_long, &q) == 0) {
        fprintf(stderr, "expected too-long URL to be refused\n");
        bad = 1;
    }
    return bad;
}
