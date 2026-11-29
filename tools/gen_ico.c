/* gen_ico.c - write assets/logo/clibretune.ico (the Windows .exe icon, packaging/windows/
 * clibretune.rc) from the app's own logo renderer (src/app/app_icon.c), so no image tools
 * are needed and the file always matches what the windows show.
 *
 *   cc -O2 -Isrc tools/gen_ico.c src/app/app_icon.c -lm -o build/gen_ico
 *   build/gen_ico assets/logo/clibretune.ico
 *   build/gen_ico --png 256 assets/logo/clibretune-256.png   (one size as a PNG: the Linux
 *                                                            AppImage icon, packaging/linux)
 * (tools/gen_logo.py runs both after writing the SVGs.)
 *
 * Images 16, 24, 32, 48, 64, 128 and 256 px, 32-bit with alpha: up to 48 px as BMP (every
 * Windows version reads those), larger ones as PNG (Vista and later) so the file stays small.
 * The PNGs are compressed with a small deflate of its own (fixed Huffman codes, greedy LZ77
 * matches); the output is the same on every host.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app/app_icon.h"

#define GI_N 7
static const int gi_sizes[GI_N] = { 16, 24, 32, 48, 64, 128, 256 };

typedef struct gi_buf { unsigned char *d; size_t n, cap; } gi_buf;

static void gi_put(gi_buf *b, const void *p, size_t n)
{
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        unsigned char *nd;
        while (c < b->n + n) { c *= 2; }
        nd = (unsigned char *)realloc(b->d, c);
        if (nd == NULL) { fprintf(stderr, "gen_ico: out of memory\n"); exit(1); }
        b->d = nd;
        b->cap = c;
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}

static void gi_u8(gi_buf *b, unsigned v)
{
    unsigned char c = (unsigned char)(v & 0xFFU);
    gi_put(b, &c, 1);
}

static void gi_le16(gi_buf *b, unsigned long v)
{
    gi_u8(b, (unsigned)v);
    gi_u8(b, (unsigned)(v >> 8));
}

static void gi_le32(gi_buf *b, unsigned long v)
{
    gi_le16(b, v & 0xFFFFUL);
    gi_le16(b, (v >> 16) & 0xFFFFUL);
}

static void gi_be32(gi_buf *b, unsigned long v)
{
    gi_u8(b, (unsigned)(v >> 24)); gi_u8(b, (unsigned)(v >> 16));
    gi_u8(b, (unsigned)(v >> 8)); gi_u8(b, (unsigned)v);
}

/* ---- BMP image (inside an ICO: BITMAPINFOHEADER with double height, bottom-up BGRA rows,
 * then the 1-bit AND mask, set where the pixel is fully transparent) ---- */
static void gi_bmp(gi_buf *b, const lt_u32 *px, int n)
{
    int x, y, mrow = (n + 31) / 32 * 4;
    gi_le32(b, 40); gi_le32(b, (unsigned long)n); gi_le32(b, (unsigned long)(2 * n));
    gi_le16(b, 1); gi_le16(b, 32); gi_le32(b, 0);
    gi_le32(b, (unsigned long)(n * n * 4 + mrow * n));
    gi_le32(b, 0); gi_le32(b, 0); gi_le32(b, 0); gi_le32(b, 0);
    for (y = n - 1; y >= 0; y--) {
        for (x = 0; x < n; x++) { gi_le32(b, px[y * n + x]); }      /* B, G, R, A */
    }
    for (y = n - 1; y >= 0; y--) {
        for (x = 0; x < mrow; x++) {
            unsigned v = 0;
            int bit;
            for (bit = 0; bit < 8; bit++) {
                int xx = x * 8 + bit;
                if (xx < n && (px[y * n + xx] >> 24) == 0) { v |= 0x80U >> bit; }
            }
            gi_u8(b, v);
        }
    }
}

/* ---- deflate (RFC 1951) with the fixed Huffman codes ---- */
typedef struct gi_bits { gi_buf *b; unsigned long acc; int nb; } gi_bits;

static void gi_bits_put(gi_bits *w, unsigned long v, int n)     /* LSB first */
{
    w->acc |= v << w->nb;
    w->nb += n;
    while (w->nb >= 8) { gi_u8(w->b, (unsigned)(w->acc & 0xFFUL)); w->acc >>= 8; w->nb -= 8; }
}

static void gi_huff(gi_bits *w, unsigned long code, int n)       /* Huffman codes: MSB first */
{
    unsigned long r = 0;
    int i;
    for (i = 0; i < n; i++) { r = (r << 1) | ((code >> i) & 1UL); }
    gi_bits_put(w, r, n);
}

static void gi_lit(gi_bits *w, unsigned v)
{
    if (v < 144) { gi_huff(w, 0x30UL + v, 8); }
    else if (v < 256) { gi_huff(w, 0x190UL + (v - 144), 9); }
    else if (v < 280) { gi_huff(w, (unsigned long)(v - 256), 7); }
    else { gi_huff(w, 0xC0UL + (v - 280), 8); }
}

static const unsigned gi_lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                       35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const int gi_lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const unsigned gi_dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                       257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                       8193, 12289, 16385, 24577 };
static const int gi_dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                                 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static void gi_match(gi_bits *w, unsigned len, unsigned dist)
{
    int i = 28, j = 29;
    while (gi_lbase[i] > len) { i--; }
    gi_lit(w, (unsigned)(257 + i));
    gi_bits_put(w, (unsigned long)(len - gi_lbase[i]), gi_lext[i]);
    while (gi_dbase[j] > dist) { j--; }
    gi_huff(w, (unsigned long)j, 5);
    gi_bits_put(w, (unsigned long)(dist - gi_dbase[j]), gi_dext[j]);
}

#define GI_HBITS 15
#define GI_WIN 32768U

/* zlib stream of d[0..n) into b */
static void gi_zlib(gi_buf *b, const unsigned char *d, size_t n)
{
    gi_bits w;
    long *head = (long *)malloc(sizeof(long) << GI_HBITS);
    long *prev = (long *)malloc(sizeof(long) * (n + 1));
    unsigned long a1 = 1, a2 = 0;
    size_t i, k;
    if (head == NULL || prev == NULL) { fprintf(stderr, "gen_ico: out of memory\n"); exit(1); }
    for (k = 0; k < ((size_t)1 << GI_HBITS); k++) { head[k] = -1; }
    gi_u8(b, 0x78); gi_u8(b, 0x01);
    w.b = b; w.acc = 0; w.nb = 0;
    gi_bits_put(&w, 1, 1);          /* final block */
    gi_bits_put(&w, 1, 2);          /* fixed Huffman codes */
    i = 0;
    while (i < n) {
        unsigned best = 0, bdist = 0;
        if (i + 3 <= n) {
            unsigned h = ((unsigned)d[i] << 10 ^ (unsigned)d[i + 1] << 5 ^ (unsigned)d[i + 2]) &
                         ((1U << GI_HBITS) - 1U);
            long c = head[h];
            int chain = 64;
            while (c >= 0 && i - (size_t)c <= GI_WIN && chain-- > 0) {
                size_t m = 0, lim = n - i < 258 ? n - i : 258;
                while (m < lim && d[(size_t)c + m] == d[i + m]) { m++; }
                if (m > best) { best = (unsigned)m; bdist = (unsigned)(i - (size_t)c); }
                if (m == lim) { break; }
                c = prev[c];
            }
            prev[i] = head[h];
            head[h] = (long)i;
        }
        if (best >= 3) {
            gi_match(&w, best, bdist);
            for (k = 1; k < best; k++) {        /* index the matched bytes too */
                size_t p = i + k;
                if (p + 3 <= n) {
                    unsigned h = ((unsigned)d[p] << 10 ^ (unsigned)d[p + 1] << 5 ^
                                  (unsigned)d[p + 2]) & ((1U << GI_HBITS) - 1U);
                    prev[p] = head[h];
                    head[h] = (long)p;
                }
            }
            i += best;
        } else {
            gi_lit(&w, d[i]);
            i++;
        }
    }
    gi_lit(&w, 256);
    if (w.nb > 0) { gi_bits_put(&w, 0, 8 - w.nb); }
    for (i = 0; i < n; i++) {
        a1 = (a1 + d[i]) % 65521UL;
        a2 = (a2 + a1) % 65521UL;
    }
    gi_be32(b, (a2 << 16) | a1);
    free(head);
    free(prev);
}

/* ---- PNG ---- */
static unsigned long gi_crc(unsigned long crc, const unsigned char *p, size_t n)
{
    size_t i;
    int k;
    crc = ~crc & 0xFFFFFFFFUL;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++) { crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL))); }
    }
    return ~crc & 0xFFFFFFFFUL;
}

static void gi_chunk(gi_buf *b, const char *type, const gi_buf *data)
{
    size_t at;
    gi_be32(b, (unsigned long)data->n);
    at = b->n;
    gi_put(b, type, 4);
    if (data->n > 0) { gi_put(b, data->d, data->n); }
    gi_be32(b, gi_crc(0, b->d + at, b->n - at));
}

static void gi_png(gi_buf *b, const lt_u32 *px, int n)
{
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    gi_buf hdr, raw, z;
    int x, y, c;
    memset(&hdr, 0, sizeof(hdr)); memset(&raw, 0, sizeof(raw)); memset(&z, 0, sizeof(z));
    gi_put(b, sig, 8);
    gi_be32(&hdr, (unsigned long)n); gi_be32(&hdr, (unsigned long)n);
    gi_u8(&hdr, 8); gi_u8(&hdr, 6); gi_u8(&hdr, 0); gi_u8(&hdr, 0); gi_u8(&hdr, 0);
    gi_chunk(b, "IHDR", &hdr);
    /* filter "Up" on every row but the first ("Sub"): the logo is mostly long flat runs */
    for (y = 0; y < n; y++) {
        gi_u8(&raw, y == 0 ? 1U : 2U);
        for (x = 0; x < n; x++) {
            lt_u32 v = px[y * n + x], o;
            if (y == 0) { o = x > 0 ? px[y * n + x - 1] : 0; } else { o = px[(y - 1) * n + x]; }
            for (c = 0; c < 4; c++) {
                static const int sh[4] = { 16, 8, 0, 24 };          /* R, G, B, A */
                gi_u8(&raw, (unsigned)(((v >> sh[c]) - (o >> sh[c])) & 0xFFU));
            }
        }
    }
    gi_zlib(&z, raw.d, raw.n);
    gi_chunk(b, "IDAT", &z);
    hdr.n = 0;
    gi_chunk(b, "IEND", &hdr);
    free(hdr.d); free(raw.d); free(z.d);
}

int main(int argc, char **argv)
{
    gi_buf img[GI_N], out;
    unsigned long off;
    int i;
    FILE *f;
    memset(&out, 0, sizeof(out));
    if (argc == 4 && strcmp(argv[1], "--png") == 0) {              /* one size, plain PNG */
        int n = atoi(argv[2]);
        lt_u32 *px;
        if (n < 16 || n > 1024) { fprintf(stderr, "gen_ico: size 16..1024\n"); return 2; }
        px = (lt_u32 *)malloc(sizeof(lt_u32) * (size_t)n * (size_t)n);
        if (px == NULL) { fprintf(stderr, "gen_ico: out of memory\n"); return 1; }
        lt_app_icon_render(px, n, 0);
        gi_png(&out, px, n);
        free(px);
        f = fopen(argv[3], "wb");
        if (f == NULL || fwrite(out.d, 1, out.n, f) != out.n || fclose(f) != 0) {
            fprintf(stderr, "gen_ico: cannot write %s\n", argv[3]);
            return 1;
        }
        printf("gen_ico: %s, %lu bytes\n", argv[3], (unsigned long)out.n);
        free(out.d);
        return 0;
    }
    if (argc != 2) { fprintf(stderr, "usage: gen_ico OUT.ico | gen_ico --png SIZE OUT.png\n"); return 2; }
    for (i = 0; i < GI_N; i++) {
        int n = gi_sizes[i];
        lt_u32 *px = (lt_u32 *)malloc(sizeof(lt_u32) * (size_t)n * (size_t)n);
        if (px == NULL) { fprintf(stderr, "gen_ico: out of memory\n"); return 1; }
        lt_app_icon_render(px, n, 0);
        memset(&img[i], 0, sizeof(img[i]));
        if (n <= 48) { gi_bmp(&img[i], px, n); } else { gi_png(&img[i], px, n); }
        free(px);
    }
    gi_le16(&out, 0); gi_le16(&out, 1); gi_le16(&out, GI_N);        /* ICONDIR */
    off = 6UL + 16UL * GI_N;
    for (i = 0; i < GI_N; i++) {                                    /* ICONDIRENTRY */
        int n = gi_sizes[i];
        gi_u8(&out, n >= 256 ? 0U : (unsigned)n); gi_u8(&out, n >= 256 ? 0U : (unsigned)n);
        gi_u8(&out, 0); gi_u8(&out, 0);
        gi_le16(&out, 1); gi_le16(&out, 32);
        gi_le32(&out, (unsigned long)img[i].n); gi_le32(&out, off);
        off += (unsigned long)img[i].n;
    }
    for (i = 0; i < GI_N; i++) { gi_put(&out, img[i].d, img[i].n); free(img[i].d); }
    f = fopen(argv[1], "wb");
    if (f == NULL || fwrite(out.d, 1, out.n, f) != out.n || fclose(f) != 0) {
        fprintf(stderr, "gen_ico: cannot write %s\n", argv[1]);
        return 1;
    }
    printf("gen_ico: %s, %lu bytes\n", argv[1], (unsigned long)out.n);
    free(out.d);
    return 0;
}
