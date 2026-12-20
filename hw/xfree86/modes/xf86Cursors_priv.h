/* SPDX-License-Identifier: MIT OR X11 */
#ifndef XF86_CURSORS_PRIV_H
#define XF86_CURSORS_PRIV_H

#include "include/cursorstr.h"
#include "include/xscale_priv.h"

typedef struct {
    CARD16 num, den;
    int width, height;
    int hot_x, hot_y;
    int source_width, source_height;
} xf86CursorGeometry;

/* The hardware image and its hotspot must use exactly the same ratio.
 * Limit the image uniformly to the plane, without changing pointer motion. */
static inline xf86CursorGeometry
xf86ScaledCursor(const CursorBits *bits, int max_width, int max_height,
                 CARD16 num, CARD16 den)
{
    if (!num || !den)
        num = den = 1;
    if (max_width > 0 && XScaleScaleDim(bits->width, num, den) > max_width) {
        num = max_width;
        den = bits->width;
    }
    if (max_height > 0 && XScaleScaleDim(bits->height, num, den) > max_height) {
        num = max_height;
        den = bits->height;
    }
    int width = XScaleScaleDim(bits->width, num, den);
    int height = XScaleScaleDim(bits->height, num, den);
    return (xf86CursorGeometry) {
        num, den, width, height,
        max(0, min(width - 1, XScaleRoundRatio(bits->xhot, num, den))),
        max(0, min(height - 1, XScaleRoundRatio(bits->yhot, num, den))),
        bits->width, bits->height
    };
}

/* Sample the centre of the destination pixel for a one-bit cursor mask. */
static inline Bool
xf86CursorSourcePoint(const xf86CursorGeometry *geometry, int *x, int *y)
{
    if (*x < 0 || *y < 0 || *x >= geometry->width || *y >= geometry->height)
        return FALSE;
    if (geometry->num != geometry->den) {
        *x = ((2LL * *x + 1) * geometry->source_width) / (2 * geometry->width);
        *y = ((2LL * *y + 1) * geometry->source_height) / (2 * geometry->height);
    }
    return TRUE;
}
#endif
