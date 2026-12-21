/* SPDX-License-Identifier: MIT OR X11
 *
 * Composite logical desktop damage into one native output buffer. Shared
 * by the modesetting DDX and the framebuffer scanout tests.
 */
#include <dix-config.h>

#include <math.h>
#include <stdlib.h>

#include "dix/dix_priv.h"
#include "dix/window_priv.h"
#include "include/picturestr.h"
#include "include/scrnintstr.h"
#include "include/xscale_priv.h"
#include "Xext/composite/compositeext_priv.h"

typedef struct {
    PicturePtr dst;
    int x, y, width, height;
    CARD16 num, den;
    RegionRec damage;
    RegionPtr frame;
} Scanout;

enum region_type { MAP_DESKTOP, MAP_DAMAGE, MAP_SHAPE };

/* Clip before narrowing to X11 region coordinates. Round shared edges
 * identically. Damage covers every sample of the bilinear filter. */
static Bool
map_region(Scanout *out, RegionPtr src, RegionPtr dst, double sx, double sy,
           double tx, double ty, enum region_type type)
{
    BoxPtr rects = RegionRects(src);
    int n = RegionNumRects(src), count = 0;
    BoxRec local, *boxes = n > 1 ? calloc(n, sizeof(*boxes)) : &local;
    Bool damage = type == MAP_DAMAGE;
    int pad = damage && (out->num != out->den) ? 1 : 0;
    int end_x = out->x + XScaleUnscaleDim(out->width, out->num, out->den);
    int end_y = out->y + XScaleUnscaleDim(out->height, out->num, out->den);

    RegionNull(dst);
    if (!boxes)
        return FALSE;
    for (int i = 0; i < n; i++) {
        double left = (rects[i].x1 - pad) * sx + tx;
        double top = (rects[i].y1 - pad) * sy + ty;
        double right = (rects[i].x2 + pad) * sx + tx;
        double bottom = (rects[i].y2 + pad) * sy + ty;
        int x1 = max(0, (int) (left + (damage ? 0 : 0.5)));
        int y1 = max(0, (int) (top + (damage ? 0 : 0.5)));
        int x2 = min(out->width, (int) (damage ? ceil(right) : floor(right + 0.5)));
        int y2 = min(out->height, (int) (damage ? ceil(bottom) : floor(bottom + 0.5)));
        /* The last logical cell can cover an extra physical pixel. Pin
         * both sides of the shared edge, including the adjacent output. */
        if (type != MAP_SHAPE) {
            if (rects[i].x1 >= end_x || rects[i].y1 >= end_y)
                continue;
            if (rects[i].x2 >= end_x)
                x2 = out->width;
            if (rects[i].y2 >= end_y)
                y2 = out->height;
        }
        if (x2 > x1 && y2 > y1)
            boxes[count++] = (BoxRec) { x1, y1, x2, y2 };
    }
    Bool ok = !count || RegionInitBoxes(dst, boxes, count);
    if (boxes != &local)
        free(boxes);
    return ok;
}

static Bool
map_desktop(Scanout *out, RegionPtr src, RegionPtr dst, Bool damage)
{
    double scale = (double) out->num / out->den;
    return map_region(out, src, dst, scale, scale, -out->x * scale,
                      -out->y * scale, damage ? MAP_DAMAGE : MAP_DESKTOP);
}

/* Source coordinates are (x * sx + tx, y * sy + ty) relative to the
 * output. Start at the visible clip to keep 16.16 translations in range. */
static Bool
paint(Scanout *out, WindowPtr win, PixmapPtr pixmap, RegionPtr clip,
      CARD8 op, double sx, double sy, double tx, double ty)
{
    BoxPtr box = RegionExtents(clip);
    PictFormatPtr format = PictureWindowFormat(win);
    XID repeat = RepeatPad;
    int error;
    double x = box->x1 * sx + tx, y = box->y1 * sy + ty;

    if (RegionNil(clip))
        return TRUE;
    if (!format || !pixmap || SetPictureClipRegion(out->dst, 0, 0, clip) != Success)
        return FALSE;

    PicturePtr src = CreatePicture(None, &pixmap->drawable, format, CPRepeat,
                                   &repeat, serverClient, &error);
    if (!src)
        return FALSE;
    if (sx != 1 || sy != 1) {
        PictTransform transform = {
            .matrix = {
                { pixman_double_to_fixed(sx), 0, pixman_double_to_fixed(x) },
                { 0, pixman_double_to_fixed(sy), pixman_double_to_fixed(y) },
                { 0, 0, IntToxFixed(1) }
            }
        };
        /* The hidden part of the root can contain an old logical snapshot
         * from IncludeInferiors. Sampling across a clip boundary would leak
         * those pixels into the visible desktop when a window moves. */
        char bilinear[] = FilterBilinear;
        if (SetPictureTransform(src, &transform) != Success ||
            (win->parent &&
             SetPictureFilter(src, bilinear, sizeof(bilinear) - 1, NULL, 0) != Success)) {
            FreePicture(src, None);
            return FALSE;
        }
        x = y = 0;
    }
    CompositePicture(op, src, NULL, out->dst, x, y, 0, 0, box->x1, box->y1,
                     box->x2 - box->x1, box->y2 - box->y1);
    FreePicture(src, None);
    return TRUE;
}

static Bool
paint_window(Scanout *out, WindowPtr win, RegionPtr clip)
{
    ScreenPtr screen = win->drawable.pScreen;
    CARD16 num, den;
    int w, h, bw = wBorderWidth(win);
    XScaleGetWindowScale(win, &num, &den);
    XScaleGetWindowLogicalRect(win, NULL, NULL, &w, &h);
    int x = XScaleRoundRatio(win->drawable.x - out->x, out->num, out->den);
    int y = XScaleRoundRatio(win->drawable.y - out->y, out->num, out->den);

    /* Never filter a matching backing just because rounding two absolute
     * edges produced a one-pixel difference at a fractional origin. */
    Bool native = (uint32_t) num * out->den == (uint32_t) den * out->num;
    double sx = native ? 1 : (double) win->drawable.width * out->den / w / out->num;
    double sy = native ? 1 : (double) win->drawable.height * out->den / h / out->num;
    if (wBoundingShape(win)) {
        RegionRec shape;
        if (!map_region(out, wBoundingShape(win), &shape, 1 / sx, 1 / sy, x, y, MAP_SHAPE))
            return FALSE;
        RegionIntersect(clip, clip, &shape);
        RegionUninit(&shape);
    }
    return paint(out, win, screen->GetWindowPixmap(win), clip,
                 win->drawable.depth == 32 ? PictOpOver : PictOpSrc,
                 sx, sy, bw - x * sx, bw - y * sy);
}

/* A WM frame already contains a logical preview for ordinary X11 reads.
 * Paint the native client directly and exclude its area from the frame.
 * This also blends an ARGB client exactly once with the content behind it. */
static int
paint_framed(WindowPtr win, void *data)
{
    Scanout *out = data;
    ScaleWindowPtr sw = XScaleGetWindowPriv(win);

    if (!win->viewable || win->redirectDraw == RedirectDrawManual)
        return WT_DONTWALKCHILDREN;
    if (sw->framed && XScaleIsScaledWindow(win) &&
        win->redirectDraw == RedirectDrawAutomatic) {
        RegionRec clip;
        if (!map_desktop(out, compGetRedirectBorderClip(win), &clip, FALSE))
            return WT_STOPWALKING;
        RegionIntersect(&clip, &clip, out->frame);
        Bool ok = paint_window(out, win, &clip) &&
                  RegionSubtract(out->frame, out->frame, &clip);
        RegionUninit(&clip);
        return ok ? WT_DONTWALKCHILDREN : WT_STOPWALKING;
    }
    return sw->has_framed_children ? WT_WALKCHILDREN : WT_DONTWALKCHILDREN;
}

static Bool
visible(WindowPtr win)
{
    return win->viewable && win->drawable.class != InputOnly &&
           win->redirectDraw == RedirectDrawAutomatic;
}

static Bool
compose(Scanout *out, ScreenPtr screen)
{
    WindowPtr root = screen->root;
    RegionRec background;
    RegionNull(&background);
    RegionCopy(&background, &out->damage);
    for (WindowPtr win = root->firstChild; win; win = win->nextSib) {
        if (!visible(win) || win->drawable.depth == 32 || wBoundingShape(win) ||
            XScaleGetWindowPriv(win)->has_framed_children)
            continue;
        BoxRec box;
        RegionRec logical, cover;
        XScaleGetLogicalBorderExtent(win, &box);
        RegionInit(&logical, &box, 1);
        if (map_desktop(out, &logical, &cover, FALSE))
            RegionSubtract(&background, &background, &cover);
        RegionUninit(&cover);
        RegionUninit(&logical);
        if (RegionNil(&background))
            break;
    }
    double step = (double) out->den / out->num;
    Bool ok = paint(out, root, screen->GetScreenPixmap(screen), &background,
                    PictOpSrc, step, step, out->x, out->y);
    RegionUninit(&background);
    if (!ok)
        return FALSE;

    for (WindowPtr win = root->lastChild; win; win = win->prevSib) {
        if (!visible(win))
            continue;
        BoxRec box;
        RegionRec logical, clip;
        XScaleGetLogicalBorderExtent(win, &box);
        RegionInit(&logical, &box, 1);
        ok = map_desktop(out, &logical, &clip, FALSE);
        RegionUninit(&logical);
        RegionIntersect(&clip, &clip, &out->damage);
        if (ok && RegionNotEmpty(&clip)) {
            if (XScaleGetWindowPriv(win)->has_framed_children) {
                out->frame = &clip;
                ok = TraverseTree(win, paint_framed, out) != WT_STOPWALKING;
            }
            if (ok && RegionNotEmpty(&clip))
                ok = paint_window(out, win, &clip);
        }
        RegionUninit(&clip);
        if (!ok)
            return FALSE;
    }
    return TRUE;
}

Bool
XScaleCompositeCrtc(PixmapPtr dst, RegionPtr damage, int x, int y,
                    CARD16 num, CARD16 den)
{
    ScreenPtr screen = dst->drawable.pScreen;
    Scanout out = { .x = x, .y = y, .num = num, .den = den,
                    .width = dst->drawable.width, .height = dst->drawable.height };
    int error;

    if (!screen->root || !XScaleIsEnabled(screen) || !num || !den || !damage)
        return FALSE;
    PictFormatPtr format = PictureWindowFormat(screen->root);
    if (!format || !map_desktop(&out, damage, &out.damage, TRUE))
        return FALSE;
    if (RegionNil(&out.damage)) {
        RegionUninit(&out.damage);
        return TRUE;
    }
    out.dst = CreatePicture(None, &dst->drawable, format, 0, NULL, serverClient, &error);
    Bool ok = out.dst && compose(&out, screen);
    if (out.dst)
        FreePicture(out.dst, None);
    RegionUninit(&out.damage);
    return ok;
}

/* The screen pixmap is the background for alpha blending. Never flatten
 * the desktop onto it for a readback. Keep the original drawable for
 * access checks and censoring, and share one snapshot across all planes. */
int
XScaleSnapshotRoot(DrawablePtr src, int x, int y, int w, int h,
                   PixmapPtr *snapshot)
{
    ScreenPtr screen = src->pScreen;

    *snapshot = NULL;
    if (src->type != DRAWABLE_WINDOW || (WindowPtr) src != screen->root ||
        !XScaleBypassRootComposite(screen) || !w || !h)
        return Success;

    int x1 = max(0, x), y1 = max(0, y);
    int x2 = min(src->width, x + w), y2 = min(src->height, y + h);
    if (x1 >= x2 || y1 >= y2)
        return Success;

    PixmapPtr tmp = screen->CreatePixmap(screen, x2 - x1, y2 - y1, src->depth, 0);
    if (!tmp)
        return BadAlloc;
    BoxRec box = { x1, y1, x2, y2 };
    RegionRec area;
    RegionInit(&area, &box, 1);
    screen->SourceValidate(src, x1, y1, x2 - x1, y2 - y1, ClipByChildren);
    Bool ok = XScaleCompositeCrtc(tmp, &area, x1, y1, 1, 1);
    RegionUninit(&area);
    if (!ok) {
        dixDestroyPixmap(tmp, None);
        return BadAlloc;
    }
    *snapshot = tmp;
    return Success;
}
