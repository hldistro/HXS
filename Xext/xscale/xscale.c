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

#include "xscale.h"

Bool noXScaleExtension = FALSE;

DevPrivateKeyRec xscaleScreenPrivKeyRec;
DevPrivateKeyRec xscaleWindowPrivKeyRec;
DevPrivateKeyRec xscaleClientPrivKeyRec;

RESTYPE XScaleSubType = 0;

static CARD16
xscale_gcd(CARD16 a, CARD16 b)
{
    while (b != 0) {
        CARD16 t = a % b;
        a = b;
        b = t;
    }
    return a ? a : 1;
}

static void
xscale_reduce(CARD16 *num, CARD16 *den)
{
    CARD16 g = xscale_gcd(*num, *den);
    *num /= g;
    *den /= g;
}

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
    if (!ss)
        return FALSE;
    return ss->composite_bypass_root || ss->compositor_client != NULL ||
           ss->builtin_scanout_active;
}

Bool
XScaleHasExternalCompositor(ScreenPtr pScreen)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    return ss && ss->compositor_client != NULL;
}

void
XScaleSetBuiltinScanout(ScreenPtr pScreen, Bool enable)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    if (!ss)
        return;
    ss->builtin_scanout_active = enable;
    ss->composite_bypass_root = enable || (ss->compositor_client != NULL);

    if (enable && !ss->auto_redirect_done && ss->enable_auto_redirect) {
        if (ss->enable_auto_redirect(pScreen))
            ss->auto_redirect_done = TRUE;
    }

    if (enable && pScreen->GetScreenPixmap) {
        PixmapPtr pRootPix = (*pScreen->GetScreenPixmap) (pScreen);
        if (pRootPix) {
            BoxRec box = { 0, 0, pScreen->width, pScreen->height };
            RegionRec reg;
            RegionInit(&reg, &box, 1);
            DamageDamageRegion(&pRootPix->drawable, &reg);
            RegionUninit(&reg);
        }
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
    if (ss->builtin_scanout_active && !ss->auto_redirect_done && enable_auto_redirect) {
        if (enable_auto_redirect(pScreen))
            ss->auto_redirect_done = TRUE;
    }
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
XScaleReportWindowDamage(WindowPtr pWin, RegionPtr pRegion)
{
    ScreenPtr pScreen;
    int lx = 0, ly = 0, lw = 0, lh = 0;
    CARD16 snum = 1, sden = 1;
    RegionRec logical_reg;

    if (!pWin || !pRegion || RegionNil(pRegion))
        return;
    pScreen = pWin->drawable.pScreen;
    if (!pScreen || !pScreen->root || pWin == pScreen->root)
        return;

    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
    if (!XScaleIsTopLevelWindow(pWin)) {
        lx = pWin->drawable.x;
        ly = pWin->drawable.y;
    }
    XScaleGetWindowScale(pWin, &snum, &sden);

    if (snum == sden) {
        RegionNull(&logical_reg);
        RegionCopy(&logical_reg, pRegion);
        RegionTranslate(&logical_reg, lx, ly);
    } else {
        int n = RegionNumRects(pRegion);
        BoxPtr rects = RegionRects(pRegion);
        BoxRec *out = calloc((size_t) n, sizeof(BoxRec));
        int count = 0;

        if (!out)
            return;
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

            out[count].x1 = (short) (lx + bx1);
            out[count].y1 = (short) (ly + by1);
            out[count].x2 = (short) (lx + bx2);
            out[count].y2 = (short) (ly + by2);
            if (out[count].x2 > out[count].x1 && out[count].y2 > out[count].y1)
                count++;
        }
        if (count == 0) {
            free(out);
            return;
        }
        RegionInitBoxes(&logical_reg, out, count);
        free(out);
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

    if (!pWin || !XScaleIsTopLevelWindow(pWin))
        return;
    pScreen = pWin->drawable.pScreen;
    if (!pScreen)
        return;

    bw = wBorderWidth(pWin);
    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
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
    box->x2 = crtc->x + w;
    box->y2 = crtc->y + h;
}

Bool
XScaleSetCrtcScale(RRCrtcPtr crtc, CARD16 num, CARD16 den)
{
    ScreenPtr pScreen;
    rrScrPrivPtr pScrPriv;
    ScaleScreenPtr ss;
    int phys_w = 0, phys_h = 0;
    int max_x = 0, max_y = 0;
    Bool any_scaled = FALSE;

    if (!crtc || num == 0 || den == 0)
        return FALSE;

    /* Clamp to [0.25x, 8.0x] to avoid extreme/degenerate allocations. */
    if ((uint32_t) num * 4 < (uint32_t) den ||
        (uint32_t) num > (uint32_t) den * 8)
        return FALSE;

    xscale_reduce(&num, &den);

    pScreen = crtc->pScreen;
    if (!pScreen)
        return FALSE;
    pScrPriv = rrGetScrPriv(pScreen);
    if (!pScrPriv)
        return FALSE;

    crtc->scale_num = num;
    crtc->scale_den = den;

    if (crtc->mode) {
        RRCrtcGetPhysicalScanoutSize(crtc, &phys_w, &phys_h);
        crtc->logical_w = XScaleUnscaleDim(phys_w, num, den);
        crtc->logical_h = XScaleUnscaleDim(phys_h, num, den);
    } else {
        crtc->logical_w = 0;
        crtc->logical_h = 0;
    }

    ss = XScaleGetScreenPriv(pScreen);
    if (ss && ss->sync_crtc)
        ss->sync_crtc(pScreen, crtc);

    RRCrtcChanged(crtc, TRUE);

    for (int i = 0; i < pScrPriv->numCrtcs; i++) {
        RRCrtcPtr c = pScrPriv->crtcs[i];
        int cw = 0, ch = 0;
        CARD16 cn = 1, cd = 1;

        if (!c->mode)
            continue;
        XScaleGetCrtcScale(c, &cn, &cd);
        if (cn != cd)
            any_scaled = TRUE;
        RRCrtcGetScanoutSize(c, &cw, &ch);
        if (c->x + cw > max_x)
            max_x = c->x + cw;
        if (c->y + ch > max_y)
            max_y = c->y + ch;
    }

    if (max_x > 0 && max_y > 0 && pScrPriv->rrScreenSetSize) {
        int new_w = max_x;
        int new_h = max_y;
        CARD32 mmW, mmH;

        if (pScrPriv->minWidth > 0 && new_w < pScrPriv->minWidth)
            new_w = pScrPriv->minWidth;
        if (pScrPriv->minHeight > 0 && new_h < pScrPriv->minHeight)
            new_h = pScrPriv->minHeight;
        if (pScrPriv->maxWidth > 0 && new_w > pScrPriv->maxWidth)
            new_w = pScrPriv->maxWidth;
        if (pScrPriv->maxHeight > 0 && new_h > pScrPriv->maxHeight)
            new_h = pScrPriv->maxHeight;

        if (any_scaled) {
            mmW = (CARD32) ((double) new_w * 25.4 / 96.0 + 0.5);
            mmH = (CARD32) ((double) new_h * 25.4 / 96.0 + 0.5);
        } else {
            mmW = (CARD32) ((double) new_w * 25.4 / 96.0 + 0.5);
            mmH = (CARD32) ((double) new_h * 25.4 / 96.0 + 0.5);
        }

        if (new_w != pScreen->width || new_h != pScreen->height) {
            RRScreenSizeSet(pScreen, (CARD16) new_w, (CARD16) new_h, mmW, mmH);
        }
    }

    RRTellChanged(pScreen);
    RRPointerScreenConfigured(pScreen);
    XScaleRecomputeAllWindows(pScreen);

    if (pScreen->GetScreenPixmap) {
        PixmapPtr pRootPix = (*pScreen->GetScreenPixmap) (pScreen);
        if (pRootPix) {
            BoxRec box = { 0, 0, pScreen->width, pScreen->height };
            RegionRec reg;
            RegionInit(&reg, &box, 1);
            DamageDamageRegion(&pRootPix->drawable, &reg);
            RegionUninit(&reg);
        }
    }

    return TRUE;
}

Bool
XScaleIsTopLevelWindow(WindowPtr pWin)
{
    return pWin && pWin->parent && !pWin->parent->parent;
}

Bool
XScaleIsScaledWindow(WindowPtr pWin)
{
    ScaleWindowPtr sw;

    if (!XScaleIsTopLevelWindow(pWin))
        return FALSE;
    sw = XScaleGetWindowPriv(pWin);
    if (!sw)
        return FALSE;
    return sw->scale_num != sw->scale_den;
}

WindowPtr
XScaleTopLevelAncestor(WindowPtr pWin)
{
    if (!pWin || !pWin->parent)
        return NULL;
    while (pWin->parent && pWin->parent->parent != NULL)
        pWin = pWin->parent;
    return pWin;
}

void
XScaleGetLogicalBorderExtent(WindowPtr pWin, BoxPtr out)
{
    int lx = 0, ly = 0, lw = 0, lh = 0;
    int bw = wBorderWidth(pWin);

    if (!out)
        return;
    if (!XScaleIsScaledWindow(pWin)) {
        *out = *RegionExtents(&pWin->borderSize);
        return;
    }

    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
    out->x1 = (short) (lx - bw);
    out->y1 = (short) (ly - bw);
    out->x2 = (short) (lx + lw + bw);
    out->y2 = (short) (ly + lh + bw);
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
            int lx = 0, ly = 0, lw = 0, lh = 0;
            CARD16 wnum = 1, wden = 1;
            int count = 0;
            XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
            XScaleGetWindowScale(pWin, &wnum, &wden);
            for (int i = 0; i < n; i++) {
                int x1 = lx + XScaleRoundRatio(rects[i].x1, wden, wnum);
                int y1 = ly + XScaleRoundRatio(rects[i].y1, wden, wnum);
                int x2 = lx + XScaleRoundRatio(rects[i].x2, wden, wnum);
                int y2 = ly + XScaleRoundRatio(rects[i].y2, wden, wnum);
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
XScaleWindowToRootCoords(WindowPtr pWin, int win_x, int win_y,
                         int *root_x, int *root_y)
{
    WindowPtr pTop = XScaleTopLevelAncestor(pWin);
    CARD16 wnum = 1, wden = 1;

    if (!pWin) {
        if (root_x) *root_x = win_x;
        if (root_y) *root_y = win_y;
        return;
    }

    if (!pTop || !XScaleIsScaledWindow(pTop)) {
        if (root_x) *root_x = pWin->drawable.x + win_x;
        if (root_y) *root_y = pWin->drawable.y + win_y;
        return;
    }

    XScaleGetWindowScale(pTop, &wnum, &wden);
    if (root_x) {
        int rel_top_x = (pWin->drawable.x - pTop->drawable.x) + win_x;
        *root_x = pTop->drawable.x + XScaleRoundRatio(rel_top_x, wden, wnum);
    }
    if (root_y) {
        int rel_top_y = (pWin->drawable.y - pTop->drawable.y) + win_y;
        *root_y = pTop->drawable.y + XScaleRoundRatio(rel_top_y, wden, wnum);
    }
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
        if (dixLookupWindow(&pWin, src->u.configureNotify.window, serverClient,
                            DixGetAttrAccess) == Success &&
            pWin && XScaleIsTopLevelWindow(pWin)) {
            ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
            if (sw && (sw->scale_num != sw->scale_den || sw->mode == XSCALE_MODE_CLIENT_VIRT) &&
                dst_buf_bytes >= sizeof(xEvent)) {
                *dst_buf = *src;
                if (XScaleClientUsesBackingCoords(client, pWin)) {
                    dst_buf->u.configureNotify.width = pWin->drawable.width;
                    dst_buf->u.configureNotify.height = pWin->drawable.height;
                    if (sw->mode == XSCALE_MODE_CLIENT_VIRT) {
                        int x = dst_buf->u.configureNotify.x;
                        int y = dst_buf->u.configureNotify.y;
                        XScaleScaleClientPoint(client, &x, &y);
                        dst_buf->u.configureNotify.x = (INT16) x;
                        dst_buf->u.configureNotify.y = (INT16) y;
                    }
                } else {
                    int lx = 0, ly = 0, lw = 0, lh = 0;
                    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
                    dst_buf->u.configureNotify.x = (INT16) lx;
                    dst_buf->u.configureNotify.y = (INT16) ly;
                    dst_buf->u.configureNotify.width = (CARD16) lw;
                    dst_buf->u.configureNotify.height = (CARD16) lh;
                }
                *out = dst_buf;
            }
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
            if (total_len <= dst_buf_bytes) {
                if (ge->evtype == XI_Motion || ge->evtype == XI_ButtonPress ||
                    ge->evtype == XI_ButtonRelease || ge->evtype == XI_KeyPress ||
                    ge->evtype == XI_KeyRelease || ge->evtype == XI_TouchBegin ||
                    ge->evtype == XI_TouchUpdate || ge->evtype == XI_TouchEnd ||
                    ge->evtype == XI_Enter || ge->evtype == XI_Leave ||
                    ge->evtype == XI_FocusIn || ge->evtype == XI_FocusOut) {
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

void
XScaleApplyBackingSize(WindowPtr pWin)
{
    ScreenPtr pScreen;
    ScaleWindowPtr sw;
    int bw, lx, ly, lw, lh;
    CARD16 snum = 1, sden = 1;
    unsigned int new_bw, new_bh;

    if (!pWin || !XScaleIsTopLevelWindow(pWin) || pWin->drawable.class == InputOnly)
        return;

    sw = XScaleGetWindowPriv(pWin);
    if (!sw || sw->updating)
        return;

    XScaleEnsureWindowLogicalInit(pWin);
    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
    XScaleGetWindowScale(pWin, &snum, &sden);

    new_bw = (unsigned int) XScaleScaleDim(lw, snum, sden);
    new_bh = (unsigned int) XScaleScaleDim(lh, snum, sden);
    if (new_bw == pWin->drawable.width && new_bh == pWin->drawable.height)
        return;

    pScreen = pWin->drawable.pScreen;
    bw = wBorderWidth(pWin);
    sw->updating = TRUE;

    if (pScreen->ConfigNotify)
        (*pScreen->ConfigNotify) (pWin, lx, ly, new_bw, new_bh, bw, pWin->nextSib);

    if (pScreen->ResizeWindow)
        (*pScreen->ResizeWindow) (pWin, lx, ly, new_bw, new_bh, pWin->nextSib);

    if (XScaleBypassRootComposite(pScreen))
        XScaleReportWindowLogicalRect(pWin);

    sw->updating = FALSE;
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
    if (sw && sw->logical_valid && XScaleIsTopLevelWindow(pWin)) {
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

    if (!client || !pWin || !XScaleIsTopLevelWindow(pWin))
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

static RRCrtcPtr
xscale_pick_crtc_for_window(WindowPtr pWin, ScaleWindowPtr sw)
{
    ScreenPtr pScreen = pWin->drawable.pScreen;
    rrScrPrivPtr pScrPriv = rrGetScrPriv(pScreen);
    int lx, ly, lw, lh;
    int cx_mid, cy_mid;
    RRCrtcPtr best_crtc = NULL;
    int64_t best_area = 0;
    int64_t owner_area = 0;
    Bool owner_valid = FALSE;
    Bool best_has_center = FALSE;

    if (!pScrPriv || pScrPriv->numCrtcs == 0)
        return NULL;

    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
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

        if (crtc == sw->owner_crtc) {
            owner_valid = TRUE;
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
        if (owner_valid)
            return sw->owner_crtc;
        for (int i = 0; i < pScrPriv->numCrtcs; i++) {
            if (pScrPriv->crtcs[i]->mode)
                return pScrPriv->crtcs[i];
        }
        return NULL;
    }

    if (owner_valid && sw->owner_crtc != best_crtc && owner_area > 0) {
        /* Apply 25% area + center hysteresis before switching monitors. */
        if (!best_has_center || best_area * 4 <= owner_area * 5)
            return sw->owner_crtc;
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
    ScaleWindowPtr sw;
    RRCrtcPtr crtc;
    CARD16 target_num = 1, target_den = 1;

    if (!XScaleIsTopLevelWindow(pWin))
        return;
    if (pWin->drawable.class == InputOnly)
        return;

    sw = XScaleGetWindowPriv(pWin);
    if (!sw)
        return;

    XScaleEnsureWindowLogicalInit(pWin);

    if (sw->mode != XSCALE_MODE_AWARE || !sw->auto_scale)
        return;

    crtc = xscale_pick_crtc_for_window(pWin, sw);
    if (crtc)
        XScaleGetCrtcScale(crtc, &target_num, &target_den);

    if (sw->owner_crtc != crtc ||
        sw->scale_num != target_num ||
        sw->scale_den != target_den) {
        sw->owner_crtc = crtc;
        sw->scale_num = target_num;
        sw->scale_den = target_den;
        XScaleApplyBackingSize(pWin);
        XScaleSendNotify(pWin, crtc);
    }
}

void
XScaleRecomputeAllWindows(ScreenPtr pScreen)
{
    WindowPtr pRoot;

    if (!pScreen || !pScreen->root)
        return;
    pRoot = pScreen->root;
    for (WindowPtr pWin = pRoot->firstChild; pWin; pWin = pWin->nextSib)
        XScaleUpdateWindowScaleForPosition(pWin);
}

void
XScaleFallbackLegacyRedirect(ScreenPtr pScreen, ClientPtr client)
{
    ScaleClientPtr sc;

    if (!pScreen || !pScreen->root || !XScaleIsEnabled(pScreen))
        return;

    sc = XScaleGetClientPriv(client);
    if (sc && sc->is_compositor)
        return;

    /* A legacy external compositor (e.g. picom) took Manual redirect:
     * reset scaled top-level windows to 1/1 so legacy compositing stays intact. */
    for (WindowPtr pWin = pScreen->root->firstChild; pWin; pWin = pWin->nextSib) {
        ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
        if (!sw || (sw->scale_num == sw->scale_den && sw->mode == XSCALE_MODE_LEGACY_1X))
            continue;
        sw->mode = XSCALE_MODE_LEGACY_1X;
        sw->auto_scale = FALSE;
        sw->scale_num = 1;
        sw->scale_den = 1;
        XScaleApplyBackingSize(pWin);
    }
}

void
XScaleHandleReparent(WindowPtr pWin, WindowPtr pPriorParent)
{
    ScaleWindowPtr sw;
    ScreenPtr pScreen;
    int bw;

    if (!pWin || !pWin->parent)
        return;

    sw = XScaleGetWindowPriv(pWin);
    if (!sw)
        return;

    pScreen = pWin->drawable.pScreen;
    bw = wBorderWidth(pWin);

    /* If reparented into a non-root WM frame, revert backing scale to 1/1
     * and restore logical pixel dimensions so child window stays consistent
     * with the parent frame clipList. */
    if (pWin->parent->parent != NULL) {
        BOOL need_resize = sw->logical_valid &&
            (pWin->drawable.width != (unsigned short) sw->logical_w ||
             pWin->drawable.height != (unsigned short) sw->logical_h);
        int rel_x = pWin->drawable.x - pWin->parent->drawable.x - bw;
        int rel_y = pWin->drawable.y - pWin->parent->drawable.y - bw;
        unsigned int lw = need_resize ? (unsigned int) sw->logical_w : pWin->drawable.width;
        unsigned int lh = need_resize ? (unsigned int) sw->logical_h : pWin->drawable.height;

        sw->mode = XSCALE_MODE_LEGACY_1X;
        sw->auto_scale = FALSE;
        sw->owner_crtc = NULL;
        sw->scale_num = 1;
        sw->scale_den = 1;
        sw->logical_valid = FALSE;

        if (need_resize && pWin->drawable.class != InputOnly && !sw->updating) {
            sw->updating = TRUE;
            if (pScreen->ConfigNotify)
                (*pScreen->ConfigNotify) (pWin, rel_x, rel_y, lw, lh, bw, pWin->nextSib);
            if (pScreen->ResizeWindow)
                (*pScreen->ResizeWindow) (pWin, rel_x, rel_y, lw, lh, pWin->nextSib);
            sw->updating = FALSE;
        }
    } else {
        int rel_x = pWin->drawable.x - pWin->parent->drawable.x - bw;
        int rel_y = pWin->drawable.y - pWin->parent->drawable.y - bw;
        if (!sw->logical_valid) {
            sw->logical_w = pWin->drawable.width;
            sw->logical_h = pWin->drawable.height;
            sw->logical_valid = TRUE;
        }
        sw->logical_x = rel_x;
        sw->logical_y = rel_y;
        XScaleUpdateWindowScaleForPosition(pWin);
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
        if (ss->compositor_client && ss->compositor_client != client)
            return FALSE;
        ss->compositor_client = client;
        ss->composite_bypass_root = TRUE;
        sc->is_compositor = TRUE;
    } else {
        if (ss->compositor_client != client)
            return FALSE;
        ss->compositor_client = NULL;
        ss->composite_bypass_root = ss->builtin_scanout_active;
        sc->is_compositor = FALSE;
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

    if (!ss->present_crtc(pScreen, crtc, pixmap, damage, in_fence_fd,
                          target_msc, out_fence_fd))
        return BadMatch;

    return Success;
}

static void
xscale_hook_window_destroy(CallbackListPtr *pcbl, ScreenPtr pScreen, WindowPtr pWin)
{
    XScaleRemoveWindowSubscribers(pWin);
}

static void
xscale_hook_window_position(CallbackListPtr *pcbl, ScreenPtr pScreen,
                            XorgScreenWindowPositionParamRec *param)
{
    if (!param || !param->window)
        return;
    XScaleUpdateWindowScaleForPosition(param->window);
}

static void
xscale_hook_screen_close(CallbackListPtr *pcbl, ScreenPtr pScreen, void *unused)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(pScreen);
    if (ss) {
        ss->compositor_client = NULL;
        ss->composite_bypass_root = FALSE;
        ss->builtin_scanout_active = FALSE;
        ss->auto_redirect_done = FALSE;
        ss->sync_crtc = NULL;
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
            ss->composite_bypass_root = ss->builtin_scanout_active;
            if (pScreen->root)
                DamageDamageRegion(&pScreen->root->drawable, &pScreen->root->winSize);
        }
    }
    sc->is_compositor = FALSE;
}

void
XScaleExtensionInit(void)
{
    if (noXScaleExtension)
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
