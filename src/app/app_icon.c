/* app_icon.c - the clibretune logo, rendered procedurally at any size (see app_icon.h).
 *
 * Every part of the logo is a shape with an exact signed distance (negative inside): the
 * rounded tile, the two arc bands with round caps, the ticks and the needle (capsules) and
 * the hub (a disc). Each pixel is composited back to front ("over"). A pixel whose centre is
 * further than 0.66 px from a shape's edge is fully in or out of it (the distances are exact,
 * so nothing nearer than that is skipped); the others take 4x4 samples, each with a coverage
 * of its own distance over a quarter pixel, which is what a vector renderer's area coverage
 * gives within a few levels. The geometry is tools/gen_logo.py's, in a 512 unit tile.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <math.h>
#include "app_icon.h"

#define AI_TILE 512.0
#define AI_CX 256.0
#define AI_CY 306.0
#define AI_R 168.0
#define AI_START 200.0      /* arc from 200 deg (lower left) clockwise ... */
#define AI_END (-20.0)      /* ... to -20 deg; 0 = right, counterclockwise positive */
#define AI_REDLINE 25.0     /* red from here clockwise */
#define AI_NEEDLE 58.0
#define AI_TILE_RX 112.0

#define AI_BG 0x0E0F11UL
#define AI_FG 0xECEBE8UL
#define AI_RED 0xE0442BUL

#define AI_RRECT 0
#define AI_ARC 1
#define AI_SEG 2
#define AI_DISC 3
#define AI_MAX_SHAPES 16

typedef struct ai_shape {
    int kind;
    double x0, y0, x1, y1;   /* segment ends; arc: end points (lo, hi); disc: centre in x0, y0 */
    double lo, span;         /* arc: first angle (degrees, counterclockwise) and its extent */
    double hw;               /* half the stroke width, or the radius */
    double cr, cg, cb;       /* colour 0..1 */
    double bx0, by0, bx1, by1;   /* bounding box */
} ai_shape;

static void ai_pt(double deg, double rad, double *x, double *y)
{
    double a = deg * LT_PI / 180.0;
    *x = AI_CX + rad * cos(a);
    *y = AI_CY - rad * sin(a);
}

static void ai_color(ai_shape *s, unsigned long rgb)
{
    s->cr = (double)((rgb >> 16) & 0xFFUL) / 255.0;
    s->cg = (double)((rgb >> 8) & 0xFFUL) / 255.0;
    s->cb = (double)(rgb & 0xFFUL) / 255.0;
}

static ai_shape *ai_add(ai_shape *sh, int *n, int kind, double hw, unsigned long rgb)
{
    ai_shape *s = &sh[*n];
    (*n)++;
    s->kind = kind;
    s->x0 = s->y0 = s->x1 = s->y1 = 0.0;
    s->lo = s->span = 0.0;
    s->hw = hw;
    ai_color(s, rgb);
    s->bx0 = s->by0 = 0.0;
    s->bx1 = s->by1 = AI_TILE;
    return s;
}

/* arc band from angle d_from clockwise to d_to (d_from > d_to), round caps */
static void ai_arc(ai_shape *sh, int *n, double d_from, double d_to, double width,
                   unsigned long rgb)
{
    ai_shape *s = ai_add(sh, n, AI_ARC, width / 2.0, rgb);
    s->lo = d_to;
    s->span = d_from - d_to;
    ai_pt(d_to, AI_R, &s->x0, &s->y0);
    ai_pt(d_from, AI_R, &s->x1, &s->y1);
    s->bx0 = AI_CX - AI_R - s->hw; s->bx1 = AI_CX + AI_R + s->hw;
    s->by0 = AI_CY - AI_R - s->hw; s->by1 = AI_CY + AI_R + s->hw;
}

static void ai_seg(ai_shape *sh, int *n, double x0, double y0, double x1, double y1, double width,
                   unsigned long rgb)
{
    ai_shape *s = ai_add(sh, n, AI_SEG, width / 2.0, rgb);
    s->x0 = x0; s->y0 = y0; s->x1 = x1; s->y1 = y1;
    s->bx0 = LT_MIN(x0, x1) - s->hw; s->bx1 = LT_MAX(x0, x1) + s->hw;
    s->by0 = LT_MIN(y0, y1) - s->hw; s->by1 = LT_MAX(y0, y1) + s->hw;
}

/* the logo's shapes, back to front; returns their count */
static int ai_build(ai_shape *sh, int small)
{
    int n = 0, i;
    double w_arc = small ? 56.0 : 40.0, w_needle = small ? 44.0 : 30.0, hub = small ? 42.0 : 30.0;
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    ai_shape *s;
    (void)ai_add(sh, &n, AI_RRECT, AI_TILE_RX, AI_BG);
    ai_arc(sh, &n, AI_START, AI_REDLINE, w_arc, AI_FG);
    ai_arc(sh, &n, AI_REDLINE, AI_END, w_arc, AI_RED);
    if (!small) {
        for (i = 0; i < 9; i++) {
            double d = AI_START - (AI_START - AI_END) * (double)i / 8.0;
            ai_pt(d, AI_R - 34.0, &x0, &y0);
            ai_pt(d, AI_R - (i % 2 == 0 ? 62.0 : 50.0), &x1, &y1);
            ai_seg(sh, &n, x0, y0, x1, y1, i % 2 == 0 ? 14.0 : 10.0,
                   d <= AI_REDLINE + 0.1 ? AI_RED : AI_FG);
        }
    }
    ai_pt(AI_NEEDLE, AI_R - (small ? 52.0 : 36.0), &x1, &y1);
    ai_seg(sh, &n, AI_CX, AI_CY, x1, y1, w_needle, AI_RED);
    s = ai_add(sh, &n, AI_DISC, hub, AI_FG);
    s->x0 = AI_CX; s->y0 = AI_CY;
    s->bx0 = AI_CX - hub; s->bx1 = AI_CX + hub;
    s->by0 = AI_CY - hub; s->by1 = AI_CY + hub;
    return n;
}

/* signed distance from (x, y) to the shape's edge, in tile units (negative inside) */
static double ai_dist(const ai_shape *s, double x, double y)
{
    double dx = 0.0, dy = 0.0, t = 0.0, qx = 0.0, qy = 0.0, ox = 0.0, oy = 0.0, d0 = 0.0, d1 = 0.0;
    switch (s->kind) {
    case AI_RRECT:
        qx = fabs(x - AI_TILE / 2.0) - (AI_TILE / 2.0 - s->hw);
        qy = fabs(y - AI_TILE / 2.0) - (AI_TILE / 2.0 - s->hw);
        ox = qx > 0.0 ? qx : 0.0;
        oy = qy > 0.0 ? qy : 0.0;
        return sqrt(ox * ox + oy * oy) + LT_MIN(LT_MAX(qx, qy), 0.0) - s->hw;
    case AI_ARC:
        dx = x - AI_CX;
        dy = AI_CY - y;
        t = atan2(dy, dx) * 180.0 / LT_PI - s->lo;
        while (t < 0.0) { t += 360.0; }
        while (t >= 360.0) { t -= 360.0; }
        if (t <= s->span) { return fabs(sqrt(dx * dx + dy * dy) - AI_R) - s->hw; }
        d0 = sqrt((x - s->x0) * (x - s->x0) + (y - s->y0) * (y - s->y0));
        d1 = sqrt((x - s->x1) * (x - s->x1) + (y - s->y1) * (y - s->y1));
        return LT_MIN(d0, d1) - s->hw;
    case AI_SEG:
        dx = s->x1 - s->x0;
        dy = s->y1 - s->y0;
        t = dx * dx + dy * dy;
        t = t > 0.0 ? ((x - s->x0) * dx + (y - s->y0) * dy) / t : 0.0;
        t = LT_CLAMP(t, 0.0, 1.0);
        qx = x - (s->x0 + t * dx);
        qy = y - (s->y0 + t * dy);
        return sqrt(qx * qx + qy * qy) - s->hw;
    default:
        return sqrt((x - s->x0) * (x - s->x0) + (y - s->y0) * (y - s->y0)) - s->hw;
    }
}

/* coverage 0..1 of the pixel centred at (x, y) (tile units, k tile units per pixel) */
static double ai_cover(const ai_shape *s, double x, double y, double k)
{
    double d = ai_dist(s, x, y), sum = 0.0, q = k / 4.0, c;
    int i, j;
    if (d >= 0.66 * k) { return 0.0; }
    if (d <= -0.66 * k) { return 1.0; }
    for (j = 0; j < 4; j++) {
        for (i = 0; i < 4; i++) {
            c = 0.5 - ai_dist(s, x + ((double)i - 1.5) * q, y + ((double)j - 1.5) * q) / q;
            sum += LT_CLAMP(c, 0.0, 1.0);
        }
    }
    return sum / 16.0;
}

static lt_u32 ai_byte(double v)
{
    double b = v * 255.0 + 0.5;
    if (!(b >= 0.0)) { return 0; }      /* also NaN */
    if (b >= 255.0) { return 255; }
    return (lt_u32)b;
}

int lt_app_icon_is_small(int size)
{
    return size <= LT_APP_ICON_SMALL_MAX ? 1 : 0;
}

void lt_app_icon_render(lt_u32 *argb, int size, int flags)
{
    ai_shape sh[AI_MAX_SHAPES];
    int n, px, py, i, small = 0;
    double k = 1.0, x = 0.0, y = 0.0, m = 0.0;
    if (argb == NULL || size < 1 || size > 4096) { return; }
    if (flags & LT_APP_ICON_FULL) { small = 0; }
    else if (flags & LT_APP_ICON_SMALL) { small = 1; }
    else { small = lt_app_icon_is_small(size); }
    n = ai_build(sh, small);
    k = AI_TILE / (double)size;
    m = 0.66 * k;
    for (py = 0; py < size; py++) {
        y = ((double)py + 0.5) * k;
        for (px = 0; px < size; px++) {
            double a = 0.0, r = 0.0, g = 0.0, b = 0.0, c;
            lt_u32 ia;
            x = ((double)px + 0.5) * k;
            for (i = 0; i < n; i++) {
                const ai_shape *s = &sh[i];
                if (x < s->bx0 - m || x > s->bx1 + m || y < s->by0 - m || y > s->by1 + m) {
                    continue;
                }
                c = ai_cover(s, x, y, k);
                if (c <= 0.0) {
                    if (i == 0) { break; }      /* outside the tile: nothing else is there */
                    continue;
                }
                a = c + a * (1.0 - c);
                r = s->cr * c + r * (1.0 - c);
                g = s->cg * c + g * (1.0 - c);
                b = s->cb * c + b * (1.0 - c);
            }
            ia = ai_byte(a);
            if (ia == 0) {
                argb[(size_t)py * (size_t)size + (size_t)px] = 0;
                continue;
            }
            if (!(flags & LT_APP_ICON_PREMUL)) {
                r /= a; g /= a; b /= a;
            } else {
                /* premultiplied channels never exceed the rounded alpha */
                double fa = (double)ia / 255.0;
                r = LT_MIN(r, fa); g = LT_MIN(g, fa); b = LT_MIN(b, fa);
            }
            argb[(size_t)py * (size_t)size + (size_t)px] =
                (ia << 24) | (ai_byte(r) << 16) | (ai_byte(g) << 8) | ai_byte(b);
        }
    }
}

void lt_app_icon_render_straight(lt_u32 *argb, int size)
{
    lt_app_icon_render(argb, size, 0);
}
