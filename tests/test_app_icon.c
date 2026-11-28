/* test_app_icon.c - the procedurally drawn logo (src/app/app_icon.c): transparency outside the
 * tile, the colours of its parts, the small variant at small sizes, sane pixel values, and the
 * committed Windows icon file made from it. */
#include <stdlib.h>
#include "lt_test.h"
#include "../src/app/app_icon.h"

#define AIT_FG 0xECEBE8UL
#define AIT_RED 0xE0442BUL
#define AIT_BG 0x0E0F11UL

/* pixel at tile coordinates (x, y) of a 512 unit tile */
static lt_u32 ait_at(const lt_u32 *p, int n, double x, double y)
{
    int px = (int)(x * (double)n / 512.0), py = (int)(y * (double)n / 512.0);
    return p[(size_t)py * (size_t)n + (size_t)px];
}

/* opaque and within tol of rgb in every channel */
static int ait_is(lt_u32 v, unsigned long rgb, int tol)
{
    int i;
    if (((v >> 24) & 0xFFUL) != 0xFFUL) { return 0; }
    for (i = 0; i < 3; i++) {
        long a = (long)((v >> (8 * i)) & 0xFFUL), b = (long)((rgb >> (8 * i)) & 0xFFUL);
        if (labs(a - b) > tol) { return 0; }
    }
    return 1;
}

static lt_u32 *ait_render(int n, int flags)
{
    lt_u32 *p = (lt_u32 *)malloc(sizeof(lt_u32) * (size_t)n * (size_t)n);
    if (p != NULL) { lt_app_icon_render(p, n, flags); }
    return p;
}

LT_TEST(test_icon_parts)
{
    static const int sizes[] = { 16, 24, 32, 48, 64, 128, 256, 512 };
    int k;
    for (k = 0; k < (int)(sizeof(sizes) / sizeof(sizes[0])); k++) {
        int n = sizes[k];
        lt_u32 *p = ait_render(n, 0);
        LT_CHECK(p != NULL);
        if (p == NULL) { continue; }
        /* transparent corners, opaque dark tile */
        LT_CHECK(p[0] == 0 && p[n - 1] == 0);
        LT_CHECK(p[(size_t)(n - 1) * (size_t)n] == 0 && p[(size_t)n * (size_t)n - 1] == 0);
        LT_CHECK(ait_is(ait_at(p, n, 256.0, 470.0), AIT_BG, 2));
        LT_CHECK(ait_is(ait_at(p, n, 4.0, 256.0), AIT_BG, 2) || n < 64);
        /* white hub, red needle, white arc at the top, red arc at the right (the redline) */
        LT_CHECK(ait_is(ait_at(p, n, 256.0, 306.0), AIT_FG, n <= 16 ? 24 : 2));
        LT_CHECK(ait_is(ait_at(p, n, 256.0 + 100.0 * 0.5299, 306.0 - 100.0 * 0.8480), AIT_RED,
                        n <= 16 ? 40 : 4));
        LT_CHECK(ait_is(ait_at(p, n, 256.0, 306.0 - 168.0), AIT_FG, n <= 16 ? 24 : 2));
        LT_CHECK(ait_is(ait_at(p, n, 256.0 + 168.0, 306.0), AIT_RED, n <= 16 ? 24 : 2));
        /* the big tick at 12 o'clock (the full variant; sharp enough to sample from 128 px) */
        if (n >= 128) {
            LT_CHECK(ait_is(ait_at(p, n, 256.0, 186.0), AIT_FG, 8));
        }
        free(p);
    }
}

LT_TEST(test_icon_variant)
{
    lt_u32 *a, *b, *c;
    int n;
    LT_CHECK(lt_app_icon_is_small(16) && lt_app_icon_is_small(32));
    LT_CHECK(!lt_app_icon_is_small(33) && !lt_app_icon_is_small(48));
    for (n = 16; n <= 48; n += 8) {
        a = ait_render(n, 0);
        b = ait_render(n, LT_APP_ICON_SMALL);
        c = ait_render(n, LT_APP_ICON_FULL);
        LT_CHECK(a != NULL && b != NULL && c != NULL);
        if (a != NULL && b != NULL && c != NULL) {
            size_t sz = sizeof(lt_u32) * (size_t)n * (size_t)n;
            LT_CHECK((memcmp(a, b, sz) == 0) == (n <= 32));
            LT_CHECK((memcmp(a, c, sz) == 0) == (n > 32));
            LT_CHECK(memcmp(b, c, sz) != 0);
        }
        free(a); free(b); free(c);
    }
    /* forced small at a large size: no tick, the tile shows through */
    a = ait_render(256, LT_APP_ICON_SMALL);
    LT_CHECK(a != NULL);
    if (a != NULL) {
        LT_CHECK(ait_is(ait_at(a, 256, 256.0, 186.0), AIT_BG, 2));
        free(a);
    }
}

LT_TEST(test_icon_values)
{
    static const int sizes[] = { 1, 2, 7, 16, 33, 100 };
    int k;
    for (k = 0; k < (int)(sizeof(sizes) / sizeof(sizes[0])); k++) {
        int n = sizes[k], i, bad = 0;
        lt_u32 *s = ait_render(n, 0), *pm = ait_render(n, LT_APP_ICON_PREMUL);
        LT_CHECK(s != NULL && pm != NULL);
        if (s == NULL || pm == NULL) { free(s); free(pm); continue; }
        for (i = 0; i < n * n; i++) {
            lt_u32 a = (s[i] >> 24) & 0xFFUL, ch;
            int j;
            if (a == 0 && s[i] != 0) { bad++; }
            if (((pm[i] >> 24) & 0xFFUL) != a) { bad++; }
            for (j = 0; j < 3; j++) {
                lt_u32 sv = (s[i] >> (8 * j)) & 0xFFUL;
                ch = (pm[i] >> (8 * j)) & 0xFFUL;
                if (ch > a) { bad++; }                          /* premultiplied: <= alpha */
                if (labs((long)ch - (long)((sv * a + 127UL) / 255UL)) > 1) { bad++; }
            }
        }
        LT_CHECK(bad == 0);
        free(s); free(pm);
    }
    {
        /* bad sizes leave the buffer alone */
        lt_u32 g[4];
        g[0] = g[1] = g[2] = g[3] = 0x12345678UL;
        lt_app_icon_render(g, 0, 0);
        lt_app_icon_render(g, -3, 0);
        lt_app_icon_render(NULL, 16, 0);
        LT_CHECK(g[0] == 0x12345678UL && g[3] == 0x12345678UL);
    }
}

static unsigned long ait_le(const unsigned char *p, int n)
{
    unsigned long v = 0;
    while (n-- > 0) { v = (v << 8) | p[n]; }
    return v;
}

static unsigned long ait_be32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) |
           (unsigned long)p[3];
}

/* assets/logo/clibretune.ico (the .exe icon, tools/gen_ico.c) holds the renderer's images:
 * 16..48 px as BMP (compared pixel by pixel), 64..256 px as RGBA PNG */
LT_TEST(test_icon_ico)
{
    static const int sizes[7] = { 16, 24, 32, 48, 64, 128, 256 };
    size_t len = 0;
    unsigned char *d = (unsigned char *)lt_file_read("assets/logo/clibretune.ico", &len);
    int i;
    LT_CHECK(d != NULL && len > 6 + 7 * 16);
    if (d == NULL || len <= 6 + 7 * 16) { lt_free(d); return; }
    LT_CHECK(ait_le(d, 2) == 0 && ait_le(d + 2, 2) == 1 && ait_le(d + 4, 2) == 7);
    for (i = 0; i < 7; i++) {
        const unsigned char *e = d + 6 + 16 * i;
        unsigned long sz = ait_le(e + 8, 4), off = ait_le(e + 12, 4);
        int n = sizes[i];
        LT_CHECK((int)(e[0] == 0 ? 256 : e[0]) == n && (int)(e[1] == 0 ? 256 : e[1]) == n);
        LT_CHECK(ait_le(e + 4, 2) == 1 && ait_le(e + 6, 2) == 32);
        LT_CHECK(off + sz <= len && sz > 40);
        if (off + sz > len || sz <= 40) { continue; }
        if (n <= 48) {
            const unsigned char *b = d + off;
            lt_u32 *p = ait_render(n, 0);
            int x, y, bad = 0;
            LT_CHECK(ait_le(b, 4) == 40 && (int)ait_le(b + 4, 4) == n &&
                     (int)ait_le(b + 8, 4) == 2 * n);
            LT_CHECK(ait_le(b + 14, 2) == 32 && sz >= 40UL + (unsigned long)(n * n * 4));
            if (p != NULL && sz >= 40UL + (unsigned long)(n * n * 4)) {
                for (y = 0; y < n; y++) {
                    for (x = 0; x < n; x++) {       /* bottom-up B, G, R, A */
                        lt_u32 v = (lt_u32)ait_le(b + 40 + 4 * ((n - 1 - y) * n + x), 4);
                        lt_u32 w = p[y * n + x];
                        int c;
                        for (c = 0; c < 4; c++) {
                            long dv = (long)((v >> (8 * c)) & 0xFFUL);
                            dv -= (long)((w >> (8 * c)) & 0xFFUL);
                            if (labs(dv) > 2) { bad++; }
                        }
                    }
                }
            }
            LT_CHECK(bad == 0);
            free(p);
        } else {
            static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
            const unsigned char *b = d + off;
            LT_CHECK(memcmp(b, sig, 8) == 0 && memcmp(b + 12, "IHDR", 4) == 0);
            LT_CHECK((int)ait_be32(b + 16) == n && (int)ait_be32(b + 20) == n);
            LT_CHECK(b[24] == 8 && b[25] == 6);     /* 8 bits per channel, RGBA */
        }
    }
    lt_free(d);
}

int main(void)
{
    LT_RUN(test_icon_parts);
    LT_RUN(test_icon_variant);
    LT_RUN(test_icon_values);
    LT_RUN(test_icon_ico);
    LT_TEST_MAIN_END
}
