/* SPDX-License-Identifier: MIT OR X11
 *
 * XScale extension: per-monitor / mixed-DPI multi-scaling core.
 */
#include <dix-config.h>

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <X11/extensions/XI2proto.h>

#include "dix/client_priv.h"
#include "dix/cursor_priv.h"
#include "dix/dix_priv.h"
#include "dix/extension_priv.h"
#include "dix/input_priv.h"
#include "dix/resource_priv.h"
#include "dix/screen_hooks_priv.h"
#include "dix/window_priv.h"
#include "include/eventstr.h"
#include "include/os.h"
#include "include/scrnintstr.h"
#include "include/windowstr.h"
#include "miext/extinit_priv.h"
#include "Xext/randr/randrstr_priv.h"
#include "Xext/composite/compositeext_priv.h"
#include "Xext/present/present_priv.h"

#include "xscale.h"

Bool noXScaleExtension = FALSE;

DevPrivateKeyRec xscaleScreenPrivKeyRec;
DevPrivateKeyRec xscaleWindowPrivKeyRec;
DevPrivateKeyRec xscaleClientPrivKeyRec;

RESTYPE XScaleSubType = 0;

ScaleScreenPtr
XScaleGetScreenPriv(ScreenPtr pScreen)
{
    if (!pScreen || noXScaleExtension || !xscaleScreenPrivKeyRec.initialized)
        return NULL;
    return dixLookupPrivate(&pScreen->devPrivates, &xscaleScreenPrivKeyRec);
}

Bool
XScaleIsEnabled(ScreenPtr pScreen)
{
    return XScaleGetScreenPriv(pScreen) != NULL;
}

ScaleWindowPtr
XScaleGetWindowPriv(WindowPtr pWin)
{
    ScaleWindowPtr sw;

    if (!pWin || noXScaleExtension || !xscaleWindowPrivKeyRec.initialized)
        return NULL;
    sw = dixLookupPrivate(&pWin->devPrivates, &xscaleWindowPrivKeyRec);
    if (sw && sw->scale_den == 0) {
        sw->scale_num = 1;
        sw->scale_den = 1;
        sw->mode = XSCALE_MODE_LEGACY_1X;
        sw->auto_scale = FALSE;
        xorg_list_init(&sw->subscribers);
    }
    return sw;
}

ScaleClientPtr
XScaleGetClientPriv(ClientPtr client)
{
    ScaleClientPtr sc;

    if (!client || noXScaleExtension || !xscaleClientPrivKeyRec.initialized)
        return NULL;
    sc = dixLookupPrivate(&client->devPrivates, &xscaleClientPrivKeyRec);
    if (sc && sc->virt_den == 0) {
        sc->virt_num = 1;
        sc->virt_den = 1;
    }
    return sc;
}

Bool
XScaleBypassRootComposite(ScreenPtr pScreen)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    return ss && ss->auto_redirect_done;
}

Bool
XScaleHasExternalCompositor(ScreenPtr pScreen)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    return ss && ss->compositor_client != NULL;
}

/* On an ordinary 1x desktop keep the normal Composite and Present paths.
 * The DDX and Composite initialize in either order. Never bypass the root
 * until all top-level redirects have actually succeeded. */
static Bool
refresh_scanout(ScreenPtr screen, ScaleScreenPtr ss)
{
    Bool needed = ss->compositor_client != NULL;

    if (!screen->root || !ss->enable_auto_redirect)
        return FALSE;
    if (ss->builtin_scanout && !needed) {
        rrScrPrivPtr rr = rrGetScrPriv(screen);
        for (int i = 0; rr && i < rr->numCrtcs; i++) {
            RRCrtcPtr crtc = rr->crtcs[i];
            if (crtc->mode && crtc->scale_num != crtc->scale_den) {
                needed = TRUE;
                break;
            }
        }
    }
    if (needed != ss->auto_redirect_done) {
        if (!ss->enable_auto_redirect(screen, needed))
            return FALSE;
        ss->auto_redirect_done = needed;
        XScaleDamageScreen(screen);
    }
    return TRUE;
}

void
XScaleSetBuiltinScanout(ScreenPtr pScreen, Bool enable)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    if (ss) {
        ss->builtin_scanout = enable;
        refresh_scanout(pScreen, ss);
    }
}

void
XScaleRegisterDriverHooks(ScreenPtr pScreen,
                          XScaleCrtcSyncProc sync_crtc,
                          XScalePresentCrtcProc present_crtc)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    if (!ss)
        return;
    if (sync_crtc)
        ss->sync_crtc = sync_crtc;
    if (present_crtc)
        ss->present_crtc = present_crtc;
}

void
XScaleRegisterCompositeHook(ScreenPtr pScreen,
                            XScaleAutoRedirectProc enable_auto_redirect)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    if (!ss)
        return;
    ss->enable_auto_redirect = enable_auto_redirect;
    refresh_scanout(pScreen, ss);
}

static void
xscale_damage_screen_pixmap(ScreenPtr pScreen, RegionPtr reg)
{
    PixmapPtr pRootPix;

    if (!pScreen || !pScreen->GetScreenPixmap || RegionNil(reg))
        return;
    pRootPix = (*pScreen->GetScreenPixmap) (pScreen);
    if (!pRootPix)
        return;
    DamageDamageRegion(&pRootPix->drawable, reg);
}

void
XScaleDamageScreen(ScreenPtr screen)
{
    BoxRec box = { 0, 0, screen->width, screen->height };
    RegionRec damage;
    RegionInit(&damage, &box, 1);
    xscale_damage_screen_pixmap(screen, &damage);
    RegionUninit(&damage);
}

void
XScaleReportWindowDamage(WindowPtr pWin, RegionPtr pRegion)
{
    ScreenPtr pScreen;
    int lx, ly;
    CARD16 snum = 1, sden = 1;
    RegionRec logical_reg;

    if (!pWin || !pRegion || RegionNil(pRegion))
        return;
    pScreen = pWin->drawable.pScreen;
    if (!pScreen || !pScreen->root || pWin == pScreen->root)
        return;

    lx = pWin->drawable.x;
    ly = pWin->drawable.y;
    XScaleGetWindowScale(pWin, &snum, &sden);

    if (snum == sden) {
        RegionNull(&logical_reg);
        RegionCopy(&logical_reg, pRegion);
        RegionTranslate(&logical_reg, lx, ly);
    } else {
        ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
        int n = RegionNumRects(pRegion);
        BoxPtr rects = RegionRects(pRegion);
        BoxRec local, *out = n == 1 ? &local : calloc(n, sizeof(*out));
        int count = 0;

        if (!out) {
            XScaleReportWindowLogicalRect(pWin);
            return;
        }
        for (int i = 0; i < n; i++) {
            int x1 = rects[i].x1;
            int y1 = rects[i].y1;
            int x2 = rects[i].x2;
            int y2 = rects[i].y2;
            int bx1 = (x1 >= 0) ? (int) (((int64_t) x1 * sden) / snum)
                                : (int) (((int64_t) x1 * sden - (snum - 1)) / snum);
            int by1 = (y1 >= 0) ? (int) (((int64_t) y1 * sden) / snum)
                                : (int) (((int64_t) y1 * sden - (snum - 1)) / snum);
            int bx2 = (x2 >= 0) ? (int) (((int64_t) x2 * sden + snum - 1) / snum)
                                : (int) (((int64_t) x2 * sden) / snum);
            int by2 = (y2 >= 0) ? (int) (((int64_t) y2 * sden + snum - 1) / snum)
                                : (int) (((int64_t) y2 * sden) / snum);

            /* A fullscreen backing ends at the physical mode boundary.
             * Its final pixels may round beyond the last logical cell. */
            if (sw->logical_valid) {
                if (x1 < pWin->drawable.width)
                    bx1 = min(bx1, (int) sw->logical_w - 1);
                if (y1 < pWin->drawable.height)
                    by1 = min(by1, (int) sw->logical_h - 1);
            }
            /* A partially offscreen backing can extend past the signed
             * region limit. Intersect in wide coordinates first. */
            x1 = max(0, lx + bx1);
            y1 = max(0, ly + by1);
            x2 = min(pScreen->width, lx + bx2);
            y2 = min(pScreen->height, ly + by2);
            if (x2 > x1 && y2 > y1)
                out[count++] = (BoxRec) { x1, y1, x2, y2 };
        }
        Bool ok = count && RegionInitBoxes(&logical_reg, out, count);
        if (out != &local)
            free(out);
        if (!ok) {
            if (count)
                XScaleReportWindowLogicalRect(pWin);
            return;
        }
    }

    xscale_damage_screen_pixmap(pScreen, &logical_reg);
    RegionUninit(&logical_reg);
}

void
XScaleReportWindowLogicalRect(WindowPtr pWin)
{
    ScreenPtr pScreen;
    int lx = 0, ly = 0, lw = 0, lh = 0;
    int bw;
    BoxRec box;
    RegionRec reg;

    if (!XScaleIsManagedWindow(pWin))
        return;
    pScreen = pWin->drawable.pScreen;
    if (!pScreen)
        return;

    bw = wBorderWidth(pWin);
    XScaleGetWindowLogicalRect(pWin, NULL, NULL, &lw, &lh);
    lx = pWin->drawable.x;
    ly = pWin->drawable.y;
    box.x1 = (short) max(0, lx - bw);
    box.y1 = (short) max(0, ly - bw);
    box.x2 = (short) min((int) pScreen->width, lx + lw + bw);
    box.y2 = (short) min((int) pScreen->height, ly + lh + bw);
    if (box.x2 <= box.x1 || box.y2 <= box.y1)
        return;

    RegionInit(&reg, &box, 1);
    xscale_damage_screen_pixmap(pScreen, &reg);
    RegionUninit(&reg);
}

void
XScaleGetCrtcScale(RRCrtcPtr crtc, CARD16 *num, CARD16 *den)
{
    if (crtc && crtc->scale_num > 0 && crtc->scale_den > 0) {
        if (num) *num = crtc->scale_num;
        if (den) *den = crtc->scale_den;
    } else {
        if (num) *num = 1;
        if (den) *den = 1;
    }
}

void
XScaleGetCrtcLogicalRect(RRCrtcPtr crtc, BoxPtr box)
{
    int w = 0, h = 0;

    if (!box)
        return;
    if (!crtc || !crtc->mode) {
        *box = (BoxRec){ 0, 0, 0, 0 };
        return;
    }
    RRCrtcGetScanoutSize(crtc, &w, &h);
    box->x1 = crtc->x;
    box->y1 = crtc->y;
    box->x2 = min(INT16_MAX, crtc->x + w);
    box->y2 = min(INT16_MAX, crtc->y + h);
}

Bool
XScaleIsTopLevelWindow(WindowPtr pWin)
{
    return pWin && pWin->parent && !pWin->parent->parent;
}

/* A client that was a root child remains a scale boundary inside a WM
 * frame. Ordinary subwindows stay in their parent's backing coordinates. */
Bool
XScaleIsManagedWindow(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);

    return sw && pWin->parent && pWin->drawable.class != InputOnly &&
           (XScaleIsTopLevelWindow(pWin) || sw->framed);
}

Bool
XScaleIsScaledWindow(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    return sw && sw->scale_num != sw->scale_den;
}

WindowPtr
XScaleTopLevelAncestor(WindowPtr pWin)
{
    for (; pWin && pWin->parent; pWin = pWin->parent) {
        if (XScaleIsTopLevelWindow(pWin) || XScaleIsScaledWindow(pWin))
            return pWin;
    }
    return NULL;
}

void
XScaleGetLogicalBorderExtent(WindowPtr pWin, BoxPtr out)
{
    int bw = wBorderWidth(pWin);
    int w, h;

    if (!out)
        return;
    if (!XScaleIsScaledWindow(pWin)) {
        *out = *RegionExtents(&pWin->borderSize);
        return;
    }

    XScaleGetWindowLogicalRect(pWin, NULL, NULL, &w, &h);
    out->x1 = max(INT16_MIN, pWin->drawable.x - bw);
    out->y1 = max(INT16_MIN, pWin->drawable.y - bw);
    out->x2 = min(INT16_MAX, pWin->drawable.x + w + bw);
    out->y2 = min(INT16_MAX, pWin->drawable.y + h + bw);
}

void
XScaleGetLogicalBorderSize(WindowPtr pWin, RegionPtr out)
{
    BoxRec box;

    if (!out)
        return;
    if (!XScaleIsScaledWindow(pWin)) {
        RegionNull(out);
        RegionCopy(out, &pWin->borderSize);
        return;
    }

    XScaleGetLogicalBorderExtent(pWin, &box);
    RegionInit(out, &box, 1);

    if (wBoundingShape(pWin)) {
        RegionPtr shape = wBoundingShape(pWin);
        int n = RegionNumRects(shape);
        BoxPtr rects = RegionRects(shape);
        BoxRec *sboxes = calloc((size_t) n, sizeof(BoxRec));
        if (sboxes) {
            int lx = pWin->drawable.x, ly = pWin->drawable.y;
            CARD16 wnum = 1, wden = 1;
            int count = 0;
            XScaleGetWindowScale(pWin, &wnum, &wden);
            for (int i = 0; i < n; i++) {
                int x1 = max(box.x1, lx + XScaleRoundRatio(rects[i].x1, wden, wnum));
                int y1 = max(box.y1, ly + XScaleRoundRatio(rects[i].y1, wden, wnum));
                int x2 = min(box.x2, lx + XScaleRoundRatio(rects[i].x2, wden, wnum));
                int y2 = min(box.y2, ly + XScaleRoundRatio(rects[i].y2, wden, wnum));
                if (x2 > x1 && y2 > y1)
                    sboxes[count++] = (BoxRec){ (short) x1, (short) y1, (short) x2, (short) y2 };
            }
            if (count > 0) {
                RegionRec sreg;
                RegionInitBoxes(&sreg, sboxes, count);
                RegionIntersect(out, out, &sreg);
                RegionUninit(&sreg);
            } else {
                RegionEmpty(out);
            }
            free(sboxes);
        }
    }
}

/* First integer pointer position whose rounded backing coordinate is
 * at or beyond edge. Match the half-away-from-zero rule in miXYToWindow. */
static int
logical_edge(int edge, CARD16 num, CARD16 den)
{
    int64_t v = (2 * (int64_t) edge - 1) * den;
    int divisor = 2 * num;
    return v > 0 ? (v + divisor - 1) / divisor : 1 - (-v + divisor - 1) / divisor;
}

RegionPtr
XScaleConfinementRegion(WindowPtr win)
{
    WindowPtr top = XScaleTopLevelAncestor(win);
    if (!top || !XScaleIsScaledWindow(top))
        return &win->borderSize;

    /* The sprite keeps a reference to its constraint across events. Give
     * it window lifetime, just like the ordinary borderSize region. */
    RegionPtr reg = &XScaleGetWindowPriv(win)->confine;
    RegionUninit(reg);
    XScaleGetLogicalBorderSize(top, reg);
    RegionIntersect(reg, reg, &top->parent->winSize);
    if (top == win)
        return reg;

    CARD16 num, den;
    int x = top->drawable.x, y = top->drawable.y;
    XScaleGetWindowScale(top, &num, &den);
    BoxPtr rects = RegionRects(&win->borderSize);
    int count = RegionNumRects(&win->borderSize);
    BoxRec bounds = *RegionExtents(reg);
    RegionRec child;
    RegionNull(&child);
    for (int i = 0; i < count; i++) {
        int x1 = max(bounds.x1, x + logical_edge(rects[i].x1 - x, num, den));
        int y1 = max(bounds.y1, y + logical_edge(rects[i].y1 - y, num, den));
        int x2 = min(bounds.x2, x + logical_edge(rects[i].x2 - x, num, den));
        int y2 = min(bounds.y2, y + logical_edge(rects[i].y2 - y, num, den));
        if (x1 < x2 && y1 < y2)
            pixman_region_union_rect(&child, &child, x1, y1, x2 - x1, y2 - y1);
    }
    RegionIntersect(reg, reg, &child);
    RegionUninit(&child);
    return reg;
}

void
XScaleRootToWindowCoords(WindowPtr pWin, double root_x, double root_y,
                         double *win_x, double *win_y)
{
    WindowPtr pTop = XScaleTopLevelAncestor(pWin);
    CARD16 wnum = 1, wden = 1;

    if (!pWin) {
        if (win_x) *win_x = root_x;
        if (win_y) *win_y = root_y;
        return;
    }

    if (!pTop || !XScaleIsScaledWindow(pTop)) {
        if (win_x) *win_x = root_x - (double) pWin->drawable.x;
        if (win_y) *win_y = root_y - (double) pWin->drawable.y;
        return;
    }

    XScaleGetWindowScale(pTop, &wnum, &wden);
    if (win_x) {
        double rel_top_x = (root_x - (double) pTop->drawable.x) * (double) wnum / (double) wden;
        *win_x = rel_top_x - (double) (pWin->drawable.x - pTop->drawable.x);
    }
    if (win_y) {
        double rel_top_y = (root_y - (double) pTop->drawable.y) * (double) wnum / (double) wden;
        *win_y = rel_top_y - (double) (pWin->drawable.y - pTop->drawable.y);
    }
}

void
XScaleWindowToRootPoint(WindowPtr win, double x, double y,
                        double *rx, double *ry)
{
    WindowPtr top = XScaleTopLevelAncestor(win);

    *rx = x + (win ? win->drawable.x : 0);
    *ry = y + (win ? win->drawable.y : 0);
    if (top && XScaleIsScaledWindow(top)) {
        CARD16 num, den;
        XScaleGetWindowScale(top, &num, &den);
        *rx = top->drawable.x + (*rx - top->drawable.x) * den / num;
        *ry = top->drawable.y + (*ry - top->drawable.y) * den / num;
    }
}

void
XScaleWindowToRootCoords(WindowPtr pWin, int win_x, int win_y,
                         int *root_x, int *root_y)
{
    double rx, ry;
    XScaleWindowToRootPoint(pWin, win_x, win_y, &rx, &ry);
    if (root_x) *root_x = llround(rx);
    if (root_y) *root_y = llround(ry);
}

void
XScaleScaleClientPoint(ClientPtr client, int *x, int *y)
{
    CARD16 vnum = 1, vden = 1;
    XScaleGetClientScale(client, &vnum, &vden);
    if (vnum == vden)
        return;
    if (x) *x = XScaleRoundRatio(*x, vnum, vden);
    if (y) *y = XScaleRoundRatio(*y, vnum, vden);
}

void
XScaleUnscaleClientPoint(ClientPtr client, int *x, int *y)
{
    CARD16 vnum = 1, vden = 1;
    XScaleGetClientScale(client, &vnum, &vden);
    if (vnum == vden)
        return;
    if (x) *x = XScaleRoundRatio(*x, vden, vnum);
    if (y) *y = XScaleRoundRatio(*y, vden, vnum);
}

void
XScaleAdjustDeliveredEvent(ClientPtr client, const xEvent *src,
                           xEvent *dst_buf, size_t dst_buf_bytes,
                           const xEvent **out)
{
    CARD8 evtype;
    CARD16 vnum = 1, vden = 1;

    *out = src;
    if (!client || !src || noXScaleExtension || !xscaleScreenPrivKeyRec.initialized)
        return;

    evtype = src->u.u.type & 0x7f;

    if (evtype == ConfigureNotify) {
        WindowPtr pWin = NULL;
        Bool synthetic = src->u.u.type & 0x80;
        if (dst_buf_bytes < sizeof(xEvent) ||
            dixLookupWindow(&pWin, src->u.configureNotify.window, serverClient,
                            DixGetAttrAccess) != Success)
            return;
        if (!pWin->parent) {
            XScaleGetClientScale(client, &vnum, &vden);
            if (vnum != vden) {
                *dst_buf = *src;
                dst_buf->u.configureNotify.width =
                    XScaleScaleDim(src->u.configureNotify.width, vnum, vden);
                dst_buf->u.configureNotify.height =
                    XScaleScaleDim(src->u.configureNotify.height, vnum, vden);
                *out = dst_buf;
            }
        } else if (XScaleIsManagedWindow(pWin)) {
            ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
            Bool backing = XScaleClientUsesBackingCoords(client, pWin);

            if (sw->mode == XSCALE_MODE_LEGACY_1X || (synthetic && !backing))
                return;

            /* ConfigureWindow sends the *new* backing dimensions before
             * ResizeWindow updates the drawable. Keep the exact request for
             * the owner, including odd sizes at fractional scales. */
            *dst_buf = *src;
            if (!backing) {
                dst_buf->u.configureNotify.width = sw->logical_w;
                dst_buf->u.configureNotify.height = sw->logical_h;
            } else if (synthetic && src->u.configureNotify.width == sw->logical_w &&
                       src->u.configureNotify.height == sw->logical_h) {
                /* ICCCM notifications use the root position supplied by
                 * the WM, even when the client lives inside a frame. */
                dst_buf->u.configureNotify.width = pWin->drawable.width;
                dst_buf->u.configureNotify.height = pWin->drawable.height;
            }
            if (backing && sw->mode == XSCALE_MODE_CLIENT_VIRT) {
                int x = src->u.configureNotify.x, y = src->u.configureNotify.y;
                XScaleScaleClientPoint(client, &x, &y);
                dst_buf->u.configureNotify.x = x;
                dst_buf->u.configureNotify.y = y;
            }
            *out = dst_buf;
        }
        return;
    }

    XScaleGetClientScale(client, &vnum, &vden);
    if (vnum == vden)
        return;

    switch (evtype) {
    case MotionNotify:
    case ButtonPress:
    case ButtonRelease:
    case KeyPress:
    case KeyRelease:
    case EnterNotify:
    case LeaveNotify:
        if (dst_buf_bytes >= sizeof(xEvent)) {
            *dst_buf = *src;
            dst_buf->u.keyButtonPointer.rootX =
                (INT16) XScaleRoundRatio(src->u.keyButtonPointer.rootX, vnum, vden);
            dst_buf->u.keyButtonPointer.rootY =
                (INT16) XScaleRoundRatio(src->u.keyButtonPointer.rootY, vnum, vden);
            if (src->u.keyButtonPointer.event == src->u.keyButtonPointer.root) {
                dst_buf->u.keyButtonPointer.eventX = dst_buf->u.keyButtonPointer.rootX;
                dst_buf->u.keyButtonPointer.eventY = dst_buf->u.keyButtonPointer.rootY;
            }
            *out = dst_buf;
        }
        break;
    case GenericEvent: {
        const xGenericEvent *ge = (const xGenericEvent *) src;
        if (ge->extension == EXTENSION_MAJOR_XINPUT) {
            size_t total_len = sizeof(xGenericEvent) + (size_t) ge->length * 4;
            if (total_len >= sizeof(xXIDeviceEvent) && total_len <= dst_buf_bytes) {
                if (ge->evtype == XI_Motion || ge->evtype == XI_ButtonPress ||
                    ge->evtype == XI_ButtonRelease || ge->evtype == XI_KeyPress ||
                    ge->evtype == XI_KeyRelease || ge->evtype == XI_TouchBegin ||
                    ge->evtype == XI_TouchUpdate || ge->evtype == XI_TouchEnd ||
                    ge->evtype == XI_Enter || ge->evtype == XI_Leave ||
                    ge->evtype == XI_FocusIn || ge->evtype == XI_FocusOut ||
                    ge->evtype == XI_GesturePinchBegin || ge->evtype == XI_GesturePinchUpdate ||
                    ge->evtype == XI_GesturePinchEnd || ge->evtype == XI_GestureSwipeBegin ||
                    ge->evtype == XI_GestureSwipeUpdate || ge->evtype == XI_GestureSwipeEnd) {
                    memcpy(dst_buf, src, total_len);
                    xXIDeviceEvent *de = (xXIDeviceEvent *) dst_buf;
                    de->root_x = (FP1616) llround((double) de->root_x * (double) vnum / (double) vden);
                    de->root_y = (FP1616) llround((double) de->root_y * (double) vnum / (double) vden);
                    if (de->event == de->root) {
                        de->event_x = de->root_x;
                        de->event_y = de->root_y;
                    }
                    *out = dst_buf;
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

/* A scaled drawable must never draw directly into the logical root or
 * its WM frame. Own one redirect independently of any compositor and of
 * parent redirection, which Composite drops during reparenting. */
int
XScaleEnsureRedirect(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    ScaleScreenPtr ss = XScaleGetScreenPriv(pWin->drawable.pScreen);

    if (!sw || !ss || !ss->enable_auto_redirect)
        return BadMatch;
    if (sw->owns_redirect)
        return Success;
    int rc = compRedirectForScale(pWin, TRUE);
    if (rc == Success)
        sw->owns_redirect = TRUE;
    return rc;
}

/* Inverting a rounded logical mode does not always recover the original
 * size. Use the exact scanout dimensions for an automatic fullscreen
 * backing so a client can submit a native Present pixmap. */
void
XScaleFitFullscreen(WindowPtr win, RRCrtcPtr crtc, int x, int y, int w, int h,
                    int *width, int *height)
{
    if (crtc && crtc->mode && crtc->scale_num != crtc->scale_den &&
        x + win->parent->drawable.x == crtc->x && y + win->parent->drawable.y == crtc->y &&
        w == crtc->logical_w && h == crtc->logical_h)
        RRCrtcGetPhysicalScanoutSize(crtc, width, height);
}

int
XScaleChangeWindowMode(WindowPtr pWin, CARD8 mode, CARD16 num, CARD16 den)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    ScreenPtr screen = pWin->drawable.pScreen;
    RRCrtcPtr crtc = NULL;
    Bool automatic = mode == XSCALE_MODE_AWARE && !num && !den;
    int x, y, w, h, bw = wBorderWidth(pWin);
    int rc;

    if (!XScaleIsManagedWindow(pWin))
        return BadMatch;
    XScaleEnsureWindowLogicalInit(pWin);
    XScaleGetWindowLogicalRect(pWin, &x, &y, &w, &h);
    if (mode == XSCALE_MODE_LEGACY_1X) {
        num = den = 1;
    } else if (automatic) {
        crtc = XScalePickCrtc(pWin, x, y, w, h);
        XScaleGetCrtcScale(crtc, &num, &den);
    } else if (mode == XSCALE_MODE_CLIENT_VIRT && !num && !den) {
        XScaleGetClientScale(dixClientForWindow(pWin), &num, &den);
    }
    if (!XScaleNormalize(&num, &den))
        return BadValue;

    CARD16 fixed_num = automatic ? 0 : num;
    CARD16 fixed_den = automatic ? 0 : den;
    /* A traditional compositor interprets the named pixmap as a logical
     * window. Keep the requested policy and restore it when it lets go. */
    if (sw->manual_redirect) {
        crtc = NULL;
        num = den = 1;
    }
    RRCrtc owner = crtc ? crtc->id : None;
    Bool changed = num != sw->scale_num || den != sw->scale_den;
    Bool notify = changed || owner != sw->owner_crtc;
    int new_w = changed ? XScaleScaleDim(w, num, den) : pWin->drawable.width;
    int new_h = changed ? XScaleScaleDim(h, num, den) : pWin->drawable.height;
    if (automatic && !bw)
        XScaleFitFullscreen(pWin, crtc, x, y, w, h, &new_w, &new_h);
    Bool resize = new_w != pWin->drawable.width || new_h != pWin->drawable.height;

    if (new_w + 2 * bw > INT16_MAX || new_h + 2 * bw > INT16_MAX)
        return BadAlloc;
    Bool had_redirect = sw->owns_redirect;
    if (fixed_num != fixed_den || automatic) {
        rc = XScaleEnsureRedirect(pWin);
        if (rc != Success)
            return rc;
    }
    /* Allocate the new pixmap before publishing the new scale. */
    if (resize && screen->ConfigNotify) {
        rc = screen->ConfigNotify(pWin, x, y, new_w, new_h, bw, pWin->nextSib);
        if (rc != Success) {
            if (!had_redirect && sw->owns_redirect) {
                compRedirectForScale(pWin, FALSE);
                sw->owns_redirect = FALSE;
            }
            return rc;
        }
    }

    sw->fixed_num = fixed_num;
    sw->fixed_den = fixed_den;
    sw->scale_num = num;
    sw->scale_den = den;
    sw->mode = mode;
    sw->auto_scale = automatic;
    sw->owner_crtc = owner;
    if (resize)
        screen->ResizeWindow(pWin, x, y, new_w, new_h, pWin->nextSib);
    if (!automatic && fixed_num == fixed_den && sw->owns_redirect) {
        compRedirectForScale(pWin, FALSE);
        sw->owns_redirect = FALSE;
    }
    if (changed)
        CheckCursorConfinement(pWin);
    if (notify || resize)
        XScaleSendNotify(pWin, crtc);
    return Success;
}

typedef struct {
    WindowPtr win;
    CARD16 num, den;
    CARD8 mode;
    CARD16 width, height;
} WindowPolicy;

typedef struct {
    ClientPtr client;
    CARD16 num, den;
    size_t count, capacity;
    WindowPolicy *windows;
} ClientScaleChange;

static int
collect_client_window(WindowPtr win, void *data)
{
    ClientScaleChange *change = data;
    ScaleWindowPtr sw = XScaleGetWindowPriv(win);

    if (!sw)
        return WT_DONTWALKCHILDREN;
    if (XScaleIsManagedWindow(win) && dixClientForWindow(win) == change->client) {
        int w, h, border = 2 * wBorderWidth(win);
        XScaleGetWindowLogicalRect(win, NULL, NULL, &w, &h);
        if (XScaleScaleDim(w, change->num, change->den) + border > INT16_MAX ||
            XScaleScaleDim(h, change->num, change->den) + border > INT16_MAX)
            return WT_STOPWALKING;
        if (change->count == change->capacity) {
            size_t capacity = change->capacity ? change->capacity * 2 : 8;
            WindowPolicy *windows = reallocarray(change->windows, capacity,
                                                  sizeof(*windows));
            if (!windows)
                return WT_STOPWALKING;
            change->capacity = capacity;
            change->windows = windows;
        }
        change->windows[change->count++] = (WindowPolicy) {
            win, sw->fixed_num, sw->fixed_den, sw->mode,
            win->drawable.width, win->drawable.height
        };
    }
    return !win->parent || sw->has_framed_children ?
           WT_WALKCHILDREN : WT_DONTWALKCHILDREN;
}

/* A virtualized legacy client does not subscribe to XScaleNotify. Only its
 * view of the window changed, so keep the WM out of this resize cycle. */
static void
notify_backing_size(WindowPtr win)
{
    int bw = wBorderWidth(win);
    xEvent event = {
        .u.configureNotify.event = win->drawable.id,
        .u.configureNotify.window = win->drawable.id,
        .u.configureNotify.aboveSibling = win->nextSib ? win->nextSib->drawable.id : None,
        .u.configureNotify.x = win->origin.x - bw,
        .u.configureNotify.y = win->origin.y - bw,
        .u.configureNotify.width = win->drawable.width,
        .u.configureNotify.height = win->drawable.height,
        .u.configureNotify.borderWidth = bw,
        .u.configureNotify.override = win->overrideRedirect
    };
    event.u.u.type = ConfigureNotify;
    TryClientEvents(dixClientForWindow(win), NULL, &event, 1,
                    win->eventMask, StructureNotifyMask, NULL);
}

/* Include managed clients below WM decorations. Validate all dimensions
 * before resizing anything, and publish the connection scale last. */
int
XScaleSetClientScale(ClientPtr client, CARD16 num, CARD16 den)
{
    ClientScaleChange change = { .client = client, .num = num, .den = den };
    ScaleClientPtr sc = XScaleGetClientPriv(client);
    CARD8 mode = num == den ? XSCALE_MODE_LEGACY_1X : XSCALE_MODE_CLIENT_VIRT;
    int rc = Success;

    if (!sc || client == serverClient)
        return BadMatch;
    for (int i = 0; i < screenInfo.numScreens; i++) {
        ScreenPtr screen = screenInfo.screens[i];
        if (screen->root && WalkTree(screen, collect_client_window, &change) == WT_STOPWALKING) {
            rc = BadAlloc;
            goto out;
        }
    }
    for (size_t i = 0; i < change.count; i++) {
        rc = XScaleChangeWindowMode(change.windows[i].win, mode, num, den);
        if (rc != Success) {
            while (i) {
                WindowPolicy *old = &change.windows[--i];
                XScaleChangeWindowMode(old->win, old->mode, old->num, old->den);
            }
            goto out;
        }
    }
    Bool changed = sc->virt_num != num || sc->virt_den != den;
    sc->virt_num = num;
    sc->virt_den = den;
    for (size_t i = 0; i < change.count; i++) {
        WindowPolicy *old = &change.windows[i];
        if (changed || old->width != old->win->drawable.width ||
            old->height != old->win->drawable.height)
            notify_backing_size(old->win);
    }
 out:
    free(change.windows);
    return rc;
}

void
XScaleEnsureWindowLogicalInit(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    if (!sw || !pWin->parent)
        return;

    if (!sw->logical_valid) {
        int bw = wBorderWidth(pWin);
        sw->logical_x = pWin->drawable.x - pWin->parent->drawable.x - bw;
        sw->logical_y = pWin->drawable.y - pWin->parent->drawable.y - bw;
        sw->logical_w = pWin->drawable.width;
        sw->logical_h = pWin->drawable.height;
        sw->logical_valid = TRUE;
    }
}

void
XScaleGetWindowLogicalRect(WindowPtr pWin, int *x, int *y, int *w, int *h)
{
    ScaleWindowPtr sw;

    if (!pWin)
        return;
    sw = XScaleGetWindowPriv(pWin);
    if (sw && sw->logical_valid && XScaleIsManagedWindow(pWin)) {
        if (x) *x = sw->logical_x;
        if (y) *y = sw->logical_y;
        if (w) *w = sw->logical_w;
        if (h) *h = sw->logical_h;
        return;
    }

    if (pWin->parent) {
        int bw = wBorderWidth(pWin);
        if (x) *x = pWin->drawable.x - pWin->parent->drawable.x - bw;
        if (y) *y = pWin->drawable.y - pWin->parent->drawable.y - bw;
    } else {
        if (x) *x = pWin->drawable.x;
        if (y) *y = pWin->drawable.y;
    }
    if (w) *w = pWin->drawable.width;
    if (h) *h = pWin->drawable.height;
}

void
XScaleGetWindowScale(WindowPtr pWin, CARD16 *num, CARD16 *den)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    if (sw && sw->scale_num > 0 && sw->scale_den > 0) {
        if (num) *num = sw->scale_num;
        if (den) *den = sw->scale_den;
    } else {
        if (num) *num = 1;
        if (den) *den = 1;
    }
}

void
XScaleSetWindowLogicalRect(WindowPtr pWin, int x, int y, int w, int h)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    if (!sw)
        return;
    sw->logical_x = x;
    sw->logical_y = y;
    sw->logical_w = (CARD16) w;
    sw->logical_h = (CARD16) h;
    sw->logical_valid = TRUE;
}

void
XScaleGetClientScale(ClientPtr client, CARD16 *num, CARD16 *den)
{
    ScaleClientPtr sc = XScaleGetClientPriv(client);
    if (sc && sc->virt_num > 0 && sc->virt_den > 0) {
        if (num) *num = sc->virt_num;
        if (den) *den = sc->virt_den;
    } else {
        if (num) *num = 1;
        if (den) *den = 1;
    }
}

Bool
XScaleClientUsesBackingCoords(ClientPtr client, WindowPtr pWin)
{
    ScaleWindowPtr sw;
    ScaleClientPtr sc;

    if (!client || !XScaleIsManagedWindow(pWin))
        return FALSE;

    sc = XScaleGetClientPriv(client);
    if (sc && sc->is_compositor)
        return FALSE;

    sw = XScaleGetWindowPriv(pWin);
    if (!sw)
        return FALSE;

    if (sw->mode == XSCALE_MODE_CLIENT_VIRT && dixClientForWindow(pWin) == client)
        return TRUE;

    if (sw->mode == XSCALE_MODE_AWARE && dixClientForWindow(pWin) == client)
        return TRUE;

    return FALSE;
}

RRCrtcPtr
XScalePickCrtc(WindowPtr pWin, int lx, int ly, int lw, int lh)
{
    ScreenPtr pScreen = pWin->drawable.pScreen;
    rrScrPrivPtr pScrPriv = rrGetScrPriv(pScreen);
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    int cx_mid, cy_mid;
    RRCrtcPtr best_crtc = NULL;
    int64_t best_area = 0;
    int64_t owner_area = 0;
    RRCrtcPtr owner = NULL;
    Bool best_has_center = FALSE;

    if (!pScrPriv || pScrPriv->numCrtcs == 0)
        return NULL;

    lx += pWin->parent->drawable.x;
    ly += pWin->parent->drawable.y;
    cx_mid = lx + lw / 2;
    cy_mid = ly + lh / 2;

    for (int i = 0; i < pScrPriv->numCrtcs; i++) {
        RRCrtcPtr crtc = pScrPriv->crtcs[i];
        BoxRec cbox;
        int ix1, iy1, ix2, iy2;
        int64_t area;
        Bool has_center;

        if (!crtc->mode)
            continue;

        XScaleGetCrtcLogicalRect(crtc, &cbox);
        ix1 = lx > cbox.x1 ? lx : cbox.x1;
        iy1 = ly > cbox.y1 ? ly : cbox.y1;
        ix2 = (lx + lw) < cbox.x2 ? (lx + lw) : cbox.x2;
        iy2 = (ly + lh) < cbox.y2 ? (ly + lh) : cbox.y2;

        area = (ix2 > ix1 && iy2 > iy1)
            ? (int64_t) (ix2 - ix1) * (int64_t) (iy2 - iy1)
            : 0;
        has_center = (cx_mid >= cbox.x1 && cx_mid < cbox.x2 &&
                      cy_mid >= cbox.y1 && cy_mid < cbox.y2);

        if (crtc->id == sw->owner_crtc) {
            owner = crtc;
            owner_area = area;
        }

        if (area > best_area || (area == best_area && has_center && !best_has_center)) {
            best_area = area;
            best_crtc = crtc;
            best_has_center = has_center;
        }
    }

    if (!best_crtc) {
        /* Window is completely offscreen relative to active CRTCs: keep owner or pick first active. */
        if (owner)
            return owner;
        for (int i = 0; i < pScrPriv->numCrtcs; i++) {
            if (pScrPriv->crtcs[i]->mode)
                return pScrPriv->crtcs[i];
        }
        return NULL;
    }

    if (owner && owner != best_crtc && owner_area > 0) {
        /* Apply 25% area + center hysteresis before switching monitors. */
        if (!best_has_center || best_area * 4 <= owner_area * 5)
            return owner;
    }

    return best_crtc;
}

void
XScaleSendNotify(WindowPtr pWin, RRCrtcPtr crtc)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    ScaleSubscriberPtr sub;
    int lx, ly, lw, lh;

    if (!sw || xorg_list_is_empty(&sw->subscribers))
        return;

    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);

    xorg_list_for_each_entry(sub, &sw->subscribers, entry) {
        if (!(sub->mask & XScaleNotifyMask))
            continue;
        xXScaleNotifyEvent ev = {
            .type = (CARD8) (XScaleEventBase + XScaleNotify),
            .window = pWin->drawable.id,
            .crtc = crtc ? crtc->id : None,
            .scaleNum = sw->scale_num,
            .scaleDen = sw->scale_den,
            .backingW = pWin->drawable.width,
            .backingH = pWin->drawable.height,
            .logicalW = (CARD16) lw,
            .logicalH = (CARD16) lh,
            .logicalX = (INT16) lx,
            .logicalY = (INT16) ly,
        };
        WriteEventsToClient(sub->client, 1, (xEvent *) &ev);
    }
}

void
XScaleUpdateWindowScaleForPosition(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);

    if (sw && sw->auto_scale && XScaleIsManagedWindow(pWin))
        XScaleChangeWindowMode(pWin, XSCALE_MODE_AWARE, 0, 0);
}

static int
update_framed_window(WindowPtr win, void *data)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(win);

    if (sw->framed)
        XScaleUpdateWindowScaleForPosition(win);
    return sw->has_framed_children ? WT_WALKCHILDREN : WT_DONTWALKCHILDREN;
}

void
XScaleUpdateFramedWindows(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);

    /* Run only once the parent's move/resize and clip validation have
     * finished. A nested resize from WindowPosition corrupts valdata. */
    if (sw && sw->has_framed_children)
        TraverseTree(pWin, update_framed_window, NULL);
}

void
XScaleRecomputeAllWindows(ScreenPtr pScreen)
{
    if (!pScreen || !pScreen->root || !XScaleIsEnabled(pScreen))
        return;

    refresh_scanout(pScreen, XScaleGetScreenPriv(pScreen));
    for (WindowPtr win = pScreen->root->firstChild; win; win = win->nextSib) {
        XScaleUpdateWindowScaleForPosition(win);
        XScaleUpdateFramedWindows(win);
    }
}

void
XScaleSetManualRedirect(WindowPtr win, ClientPtr client)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(win);
    ScaleScreenPtr ss = XScaleGetScreenPriv(win->drawable.pScreen);
    Bool manual = client && ss && ss->compositor_client != client;

    if (!sw || sw->manual_redirect == manual)
        return;
    sw->manual_redirect = manual;
    if (sw->mode != XSCALE_MODE_LEGACY_1X && XScaleIsManagedWindow(win)) {
        int w = win->drawable.width, h = win->drawable.height;
        if (XScaleChangeWindowMode(win, sw->mode, sw->fixed_num, sw->fixed_den) == Success &&
            sw->mode == XSCALE_MODE_CLIENT_VIRT &&
            (w != win->drawable.width || h != win->drawable.height))
            notify_backing_size(win);
    }
}

void
XScaleHandleReparent(WindowPtr pWin, WindowPtr pPriorParent)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    WindowPtr parent = pWin->parent;

    if (!sw || !parent || pWin->drawable.class == InputOnly)
        return;

    sw->framed = parent->parent && (sw->framed || !pPriorParent->parent);
    if (sw->framed || sw->has_framed_children) {
        for (WindowPtr ancestor = parent; ancestor && ancestor->parent;
             ancestor = ancestor->parent)
            XScaleGetWindowPriv(ancestor)->has_framed_children = TRUE;
    }

    if (XScaleIsManagedWindow(pWin)) {
        XScaleEnsureWindowLogicalInit(pWin);
        sw->logical_x = pWin->origin.x - wBorderWidth(pWin);
        sw->logical_y = pWin->origin.y - wBorderWidth(pWin);
        if (sw->mode != XSCALE_MODE_LEGACY_1X)
            XScaleChangeWindowMode(pWin, sw->mode, sw->fixed_num, sw->fixed_den);
    }
}

int
XScaleAddSubscriber(ClientPtr client, WindowPtr pWin, CARD32 mask)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    ScaleSubscriberPtr sub, existing = NULL;

    if (!sw)
        return BadImplementation;

    xorg_list_for_each_entry(sub, &sw->subscribers, entry) {
        if (sub->client == client) {
            existing = sub;
            break;
        }
    }

    if (mask == 0) {
        if (existing)
            FreeResource(existing->id, RT_NONE);
        return Success;
    }

    if (existing) {
        existing->mask = mask;
        return Success;
    }

    sub = calloc(1, sizeof(*sub));
    if (!sub)
        return BadAlloc;

    sub->client = client;
    sub->pWin = pWin;
    sub->mask = mask;
    sub->id = FakeClientID(client->index);

    if (!AddResource(sub->id, XScaleSubType, sub)) {
        free(sub);
        return BadAlloc;
    }

    xorg_list_append(&sub->entry, &sw->subscribers);
    return Success;
}

void
XScaleRemoveWindowSubscribers(WindowPtr pWin)
{
    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    ScaleSubscriberPtr sub, tmp;

    if (!sw)
        return;

    xorg_list_for_each_entry_safe(sub, tmp, &sw->subscribers, entry) {
        sub->pWin = NULL;
        xorg_list_del(&sub->entry);
        FreeResource(sub->id, RT_NONE);
    }
}

static int
xscale_free_subscriber(void *value, XID id)
{
    ScaleSubscriberPtr sub = value;
    if (sub->pWin)
        xorg_list_del(&sub->entry);
    free(sub);
    return Success;
}

Bool
XScaleRegisterCompositor(ClientPtr client, WindowPtr pRoot, Bool enable)
{
    ScreenPtr pScreen;
    ScaleScreenPtr ss;
    ScaleClientPtr sc;

    if (!pRoot || pRoot->parent)
        return FALSE;
    pScreen = pRoot->drawable.pScreen;
    ss = XScaleGetScreenPriv(pScreen);
    sc = XScaleGetClientPriv(client);
    if (!ss || !sc)
        return FALSE;

    if (enable) {
        if (!ss->present_crtc || (ss->compositor_client && ss->compositor_client != client))
            return FALSE;
        ss->compositor_client = client;
        if (!refresh_scanout(pScreen, ss)) {
            ss->compositor_client = NULL;
            return FALSE;
        }
        sc->is_compositor = TRUE;
        /* Retire any direct Present scanout before the compositor takes over. */
        present_check_flips(pRoot);
        XScaleDamageScreen(pScreen);
    } else {
        if (ss->compositor_client != client)
            return FALSE;
        ss->compositor_client = NULL;
        refresh_scanout(pScreen, ss);
        XScaleDamageScreen(pScreen);
        sc->is_compositor = FALSE;
        for (int i = 0; i < screenInfo.numScreens; i++) {
            ScaleScreenPtr other = XScaleGetScreenPriv(screenInfo.screens[i]);
            if (other && other->compositor_client == client)
                sc->is_compositor = TRUE;
        }
    }
    return TRUE;
}

int
XScaleDispatchPresentCrtcPixmap(ClientPtr client,
                                RRCrtcPtr crtc,
                                PixmapPtr pixmap,
                                RegionPtr damage,
                                int in_fence_fd,
                                CARD64 target_msc,
                                int *out_fence_fd)
{
    ScreenPtr pScreen;
    ScaleScreenPtr ss;

    if (!crtc || !pixmap)
        return BadValue;

    pScreen = crtc->pScreen;
    ss = XScaleGetScreenPriv(pScreen);
    if (!ss || ss->compositor_client != client)
        return BadAccess;

    if (!ss->present_crtc)
        return BadImplementation;

    int w, h;
    RRCrtcGetPhysicalScanoutSize(crtc, &w, &h);
    if (!crtc->mode || RRCrtcIsLeased(crtc) || pixmap->drawable.pScreen != pScreen ||
        pixmap->drawable.width != w || pixmap->drawable.height != h ||
        pixmap->drawable.depth != pScreen->rootDepth)
        return BadMatch;

    if (!ss->present_crtc(pScreen, crtc, pixmap, damage, in_fence_fd,
                          target_msc, out_fence_fd))
        return BadMatch;

    return Success;
}

static void
xscale_hook_window_destroy(CallbackListPtr *pcbl, ScreenPtr pScreen, WindowPtr pWin)
{
    RegionUninit(&XScaleGetWindowPriv(pWin)->confine);
    XScaleRemoveWindowSubscribers(pWin);
}

static void
xscale_hook_window_position(CallbackListPtr *pcbl, ScreenPtr pScreen,
                            XorgScreenWindowPositionParamRec *param)
{
    WindowPtr win = param->window;
    ScaleWindowPtr sw = XScaleGetWindowPriv(win);

    /* Gravity and reparenting can move a child without ConfigureWindow. */
    if (sw && sw->logical_valid && win->parent) {
        sw->logical_x = win->origin.x - wBorderWidth(win);
        sw->logical_y = win->origin.y - wBorderWidth(win);
    }
}

static void
xscale_hook_screen_close(CallbackListPtr *pcbl, ScreenPtr pScreen, void *unused)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    if (ss) {
        ss->compositor_client = NULL;
        ss->builtin_scanout = FALSE;
        ss->auto_redirect_done = FALSE;
        ss->sync_crtc = NULL;
        ss->choose_crtc_scale = NULL;
        ss->enable_auto_redirect = NULL;
        ss->present_crtc = NULL;
    }
}

static void
xscale_hook_post_init_root_window(CallbackListPtr *pcbl, void *unused, void *call_data)
{
    ScreenPtr pScreen = call_data;
    if (!pScreen)
        return;

    dixScreenHookClose(pScreen, xscale_hook_screen_close);
    dixScreenHookWindowDestroy(pScreen, xscale_hook_window_destroy);
    dixScreenHookWindowPosition(pScreen, xscale_hook_window_position);
}

static void
xscale_hook_client_state(CallbackListPtr *pcbl, void *unused, void *call_data)
{
    NewClientInfoRec *clientinfo = call_data;
    ClientPtr client = clientinfo ? clientinfo->client : NULL;
    ScaleClientPtr sc;

    if (!client)
        return;

    if (client->clientState != ClientStateGone &&
        client->clientState != ClientStateRetained)
        return;

    sc = XScaleGetClientPriv(client);
    if (!sc || !sc->is_compositor)
        return;

    /* Automatically restore built-in fallback scanout if the external compositor exits/crashes. */
    for (int i = 0; i < screenInfo.numScreens; i++) {
        ScreenPtr pScreen = screenInfo.screens[i];
        ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
        if (ss && ss->compositor_client == client) {
            ss->compositor_client = NULL;
            if (pScreen->root) {
                refresh_scanout(pScreen, ss);
                XScaleDamageScreen(pScreen);
            }
        }
    }
    sc->is_compositor = FALSE;
}

void
XScaleExtensionInit(void)
{
    if (noXScaleExtension || noRRExtension || noCompositeExtension ||
        noRenderExtension || noDamageExtension)
        return;

    if (!dixRegisterPrivateKey(&xscaleScreenPrivKeyRec, PRIVATE_SCREEN,
                               sizeof(ScaleScreenRec)) ||
        !dixRegisterPrivateKey(&xscaleWindowPrivKeyRec, PRIVATE_WINDOW,
                               sizeof(ScaleWindowRec)) ||
        !dixRegisterPrivateKey(&xscaleClientPrivKeyRec, PRIVATE_CLIENT,
                               sizeof(ScaleClientRec))) {
        ErrorF("XScaleExtensionInit: failed to register private keys\n");
        noXScaleExtension = TRUE;
        return;
    }

    XScaleSubType = CreateNewResourceType(xscale_free_subscriber, "XScaleSubscriber");
    if (!XScaleSubType) {
        ErrorF("XScaleExtensionInit: failed to create resource type\n");
        noXScaleExtension = TRUE;
        return;
    }

    if (!AddCallback(&PostInitRootWindowCallback, xscale_hook_post_init_root_window, NULL) ||
        !AddCallback(&ClientStateCallback, xscale_hook_client_state, NULL)) {
        ErrorF("XScaleExtensionInit: failed to register callbacks\n");
        noXScaleExtension = TRUE;
        return;
    }

    XScaleProtoExtensionInit();
}
