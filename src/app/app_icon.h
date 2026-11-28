/* app_icon.h - the clibretune logo (a tachometer on a dark rounded tile), drawn procedurally.
 *
 * The geometry is the one tools/gen_logo.py writes to assets/logo/clibretune.svg (full, for
 * 48 px and up) and assets/logo/clibretune-small.svg (16-32 px: no ticks, heavier strokes);
 * keep the two in step. Nothing here depends on the toolkit, so tools/gen_ico.c can link it
 * on its own.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef LT_APP_ICON_H
#define LT_APP_ICON_H

#include "../lt.h"

LT_BEGIN_DECLS

/* sizes up to this many pixels use the small variant */
#define LT_APP_ICON_SMALL_MAX 32

/* flags of lt_app_icon_render */
#define LT_APP_ICON_PREMUL 1   /* premultiplied ARGB (colour already multiplied by alpha) */
#define LT_APP_ICON_FULL 2     /* the full variant whatever the size */
#define LT_APP_ICON_SMALL 4    /* the small variant whatever the size */

/* Render the logo into argb[size * size] (row-major, top row first), one 0xAARRGGBB word per
 * pixel: straight (not premultiplied) alpha unless LT_APP_ICON_PREMUL. Outside the rounded tile
 * the pixels are fully transparent (0). Antialiased (4x4 supersampling of exact distances
 * along the edges). size 1..4096; anything else leaves argb untouched. */
void lt_app_icon_render(lt_u32 *argb, int size, int flags);

/* straight ARGB in the variant for the size: the renderer handed to lt_backend_set_icon */
void lt_app_icon_render_straight(lt_u32 *argb, int size);

/* 1 when size uses the small variant (size <= LT_APP_ICON_SMALL_MAX) */
int lt_app_icon_is_small(int size);

LT_END_DECLS

#endif /* LT_APP_ICON_H */
