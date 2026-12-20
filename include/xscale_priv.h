/* SPDX-License-Identifier: MIT OR X11
 *
 * Internal server interface for XScale per-monitor / mixed-DPI multi-scaling.
 */
#ifndef _XSERVER_XSCALE_PRIV_H
#define _XSERVER_XSCALE_PRIV_H

#include <X11/Xdefs.h>
#include <X11/Xmd.h>

#include "include/dix.h"
#include "include/misc.h"
#include "include/pixmap.h"
#include "include/regionstr.h"
#include "include/screenint.h"
#include "include/window.h"
#include "include/randrstr.h"
#include "Xext/xscale/xscaleproto.h"

typedef struct _ScaleWindowRec {
    INT32 logical_x, logical_y;
    CARD16 logical_w, logical_h;
    CARD16 scale_num, scale_den;
    CARD8 mode;
    Bool auto_scale;
    Bool logical_valid;
    Bool updating;
    RRCrtcPtr owner_crtc;
    struct xorg_list subscribers;
} ScaleWindowRec, *ScaleWindowPtr;

typedef struct _ScaleClientRec {
    CARD16 virt_num, virt_den;
    Bool is_compositor;
    Bool is_logical_wm;
} ScaleClientRec, *ScaleClientPtr;

typedef Bool (*XScaleCrtcSyncProc)(ScreenPtr pScreen, RRCrtcPtr crtc);
typedef Bool (*XScaleAutoRedirectProc)(ScreenPtr pScreen);
typedef Bool (*XScalePresentCrtcProc)(ScreenPtr pScreen,
                                      RRCrtcPtr crtc,
                                      PixmapPtr pixmap,
                                      RegionPtr damage,
                                      int in_fence_fd,
                                      CARD64 target_msc,
                                      int *out_fence_fd);

typedef struct _ScaleScreenRec {
    ClientPtr compositor_client;
    Bool composite_bypass_root;
    Bool builtin_scanout_active;
    Bool auto_redirect_done;
    XScaleCrtcSyncProc sync_crtc;
    XScaleAutoRedirectProc enable_auto_redirect;
    XScalePresentCrtcProc present_crtc;
} ScaleScreenRec, *ScaleScreenPtr;

/* Overflow-safe half-up rational rounding: round(val * num / den). */
static inline int
XScaleRoundRatio(int val, CARD16 num, CARD16 den)
{
    int64_t num64, den64;

    if (den == 0 || num == 0 || num == den)
        return val;

    num64 = (int64_t) val * (int64_t) num;
    den64 = (int64_t) den;

    if (num64 >= 0)
        return (int) ((num64 + den64 / 2) / den64);
    else
        return (int) ((num64 - den64 / 2) / den64);
}

/* Dimension scaling: guarantees >= 1 when dim > 0. */
static inline int
XScaleScaleDim(int dim, CARD16 num, CARD16 den)
{
    int res;

    if (dim <= 0)
        return 0;
    if (den == 0 || num == 0 || num == den)
        return dim;
    res = XScaleRoundRatio(dim, num, den);
    return res < 1 ? 1 : res;
}

/* Inverse dimension scaling: round(dim * den / num), >= 1 when dim > 0. */
static inline int
XScaleUnscaleDim(int dim, CARD16 num, CARD16 den)
{
    return XScaleScaleDim(dim, den, num);
}

#ifdef CONFIG_XSCALE

extern _X_EXPORT Bool XScaleIsEnabled(ScreenPtr pScreen);
extern _X_EXPORT ScaleScreenPtr XScaleGetScreenPriv(ScreenPtr pScreen);
extern _X_EXPORT ScaleWindowPtr XScaleGetWindowPriv(WindowPtr pWin);
extern _X_EXPORT ScaleClientPtr XScaleGetClientPriv(ClientPtr client);

extern _X_EXPORT Bool XScaleBypassRootComposite(ScreenPtr pScreen);
extern _X_EXPORT Bool XScaleHasExternalCompositor(ScreenPtr pScreen);
extern _X_EXPORT void XScaleSetBuiltinScanout(ScreenPtr pScreen, Bool enable);
extern _X_EXPORT void XScaleRegisterDriverHooks(ScreenPtr pScreen,
                                                XScaleCrtcSyncProc sync_crtc,
                                                XScalePresentCrtcProc present_crtc);
extern _X_EXPORT void XScaleRegisterCompositeHook(ScreenPtr pScreen,
                                                  XScaleAutoRedirectProc enable_auto_redirect);
extern _X_EXPORT void XScaleReportWindowDamage(WindowPtr pWin, RegionPtr pRegion);
extern _X_EXPORT void XScaleReportWindowLogicalRect(WindowPtr pWin);

extern _X_EXPORT Bool XScaleSetCrtcScale(RRCrtcPtr crtc, CARD16 num, CARD16 den);
extern _X_EXPORT void XScaleGetCrtcScale(RRCrtcPtr crtc, CARD16 *num, CARD16 *den);
extern _X_EXPORT void XScaleGetCrtcLogicalRect(RRCrtcPtr crtc, BoxPtr box);

extern _X_EXPORT Bool XScaleIsTopLevelWindow(WindowPtr pWin);
extern _X_EXPORT Bool XScaleIsScaledWindow(WindowPtr pWin);
extern _X_EXPORT WindowPtr XScaleTopLevelAncestor(WindowPtr pWin);
extern _X_EXPORT void XScaleGetWindowLogicalRect(WindowPtr pWin, int *x, int *y, int *w, int *h);
extern _X_EXPORT void XScaleGetWindowScale(WindowPtr pWin, CARD16 *num, CARD16 *den);
extern _X_EXPORT void XScaleSetWindowLogicalRect(WindowPtr pWin, int x, int y, int w, int h);
extern _X_EXPORT void XScaleEnsureWindowLogicalInit(WindowPtr pWin);
extern _X_EXPORT void XScaleApplyBackingSize(WindowPtr pWin);
extern _X_EXPORT void XScaleRecomputeAllWindows(ScreenPtr pScreen);
extern _X_EXPORT void XScaleUpdateWindowScaleForPosition(WindowPtr pWin);
extern _X_EXPORT void XScaleGetLogicalBorderExtent(WindowPtr pWin, BoxPtr out);
extern _X_EXPORT void XScaleGetLogicalBorderSize(WindowPtr pWin, RegionPtr out);
extern _X_EXPORT void XScaleRootToWindowCoords(WindowPtr pWin, double root_x, double root_y,
                                               double *win_x, double *win_y);
extern _X_EXPORT void XScaleWindowToRootCoords(WindowPtr pWin, int win_x, int win_y,
                                               int *root_x, int *root_y);
extern _X_EXPORT void XScaleScaleClientPoint(ClientPtr client, int *x, int *y);
extern _X_EXPORT void XScaleUnscaleClientPoint(ClientPtr client, int *x, int *y);
extern _X_EXPORT void XScaleAdjustDeliveredEvent(ClientPtr client, const xEvent *src,
                                                 xEvent *dst_buf, size_t dst_buf_bytes,
                                                 const xEvent **out);

extern _X_EXPORT void XScaleGetClientScale(ClientPtr client, CARD16 *num, CARD16 *den);
extern _X_EXPORT Bool XScaleClientUsesBackingCoords(ClientPtr client, WindowPtr pWin);
extern _X_EXPORT void XScaleFallbackLegacyRedirect(ScreenPtr pScreen, ClientPtr client);
extern _X_EXPORT void XScaleHandleReparent(WindowPtr pWin, WindowPtr pPriorParent);

#else

static inline Bool XScaleIsEnabled(ScreenPtr pScreen) { return FALSE; }
static inline ScaleScreenPtr XScaleGetScreenPriv(ScreenPtr pScreen) { return NULL; }
static inline ScaleWindowPtr XScaleGetWindowPriv(WindowPtr pWin) { return NULL; }
static inline ScaleClientPtr XScaleGetClientPriv(ClientPtr client) { return NULL; }
static inline Bool XScaleBypassRootComposite(ScreenPtr pScreen) { return FALSE; }
static inline Bool XScaleHasExternalCompositor(ScreenPtr pScreen) { return FALSE; }
static inline void XScaleSetBuiltinScanout(ScreenPtr pScreen, Bool enable) {}
static inline void XScaleRegisterDriverHooks(ScreenPtr pScreen,
                                             XScaleCrtcSyncProc sync_crtc,
                                             XScalePresentCrtcProc present_crtc) {}
static inline void XScaleRegisterCompositeHook(ScreenPtr pScreen,
                                               XScaleAutoRedirectProc enable_auto_redirect) {}
static inline void XScaleReportWindowDamage(WindowPtr pWin, RegionPtr pRegion) {}
static inline void XScaleReportWindowLogicalRect(WindowPtr pWin) {}
static inline Bool XScaleSetCrtcScale(RRCrtcPtr crtc, CARD16 num, CARD16 den) { return FALSE; }
static inline void XScaleGetCrtcScale(RRCrtcPtr crtc, CARD16 *num, CARD16 *den)
{
    if (num) *num = 1;
    if (den) *den = 1;
}
static inline void XScaleGetCrtcLogicalRect(RRCrtcPtr crtc, BoxPtr box)
{
    if (box) *box = (BoxRec){ 0, 0, 0, 0 };
}
static inline Bool XScaleIsTopLevelWindow(WindowPtr pWin) { return FALSE; }
static inline Bool XScaleIsScaledWindow(WindowPtr pWin) { return FALSE; }
static inline WindowPtr XScaleTopLevelAncestor(WindowPtr pWin) { return NULL; }
static inline void XScaleGetWindowLogicalRect(WindowPtr pWin, int *x, int *y, int *w, int *h) {}
static inline void XScaleGetWindowScale(WindowPtr pWin, CARD16 *num, CARD16 *den)
{
    if (num) *num = 1;
    if (den) *den = 1;
}
static inline void XScaleSetWindowLogicalRect(WindowPtr pWin, int x, int y, int w, int h) {}
static inline void XScaleEnsureWindowLogicalInit(WindowPtr pWin) {}
static inline void XScaleApplyBackingSize(WindowPtr pWin) {}
static inline void XScaleRecomputeAllWindows(ScreenPtr pScreen) {}
static inline void XScaleUpdateWindowScaleForPosition(WindowPtr pWin) {}
static inline void XScaleGetLogicalBorderExtent(WindowPtr pWin, BoxPtr out) {}
static inline void XScaleGetLogicalBorderSize(WindowPtr pWin, RegionPtr out) {}
static inline void XScaleRootToWindowCoords(WindowPtr pWin, double root_x, double root_y,
                                            double *win_x, double *win_y)
{
    if (win_x) *win_x = root_x - (pWin ? pWin->drawable.x : 0);
    if (win_y) *win_y = root_y - (pWin ? pWin->drawable.y : 0);
}
static inline void XScaleWindowToRootCoords(WindowPtr pWin, int win_x, int win_y,
                                            int *root_x, int *root_y)
{
    if (root_x) *root_x = (pWin ? pWin->drawable.x : 0) + win_x;
    if (root_y) *root_y = (pWin ? pWin->drawable.y : 0) + win_y;
}
static inline void XScaleScaleClientPoint(ClientPtr client, int *x, int *y) {}
static inline void XScaleUnscaleClientPoint(ClientPtr client, int *x, int *y) {}
static inline void XScaleAdjustDeliveredEvent(ClientPtr client, const xEvent *src,
                                              xEvent *dst_buf, size_t dst_buf_bytes,
                                              const xEvent **out)
{
    *out = src;
}
static inline void XScaleGetClientScale(ClientPtr client, CARD16 *num, CARD16 *den)
{
    if (num) *num = 1;
    if (den) *den = 1;
}
static inline Bool XScaleClientUsesBackingCoords(ClientPtr client, WindowPtr pWin) { return FALSE; }
static inline void XScaleFallbackLegacyRedirect(ScreenPtr pScreen, ClientPtr client) {}
static inline void XScaleHandleReparent(WindowPtr pWin, WindowPtr pPriorParent) {}

#endif /* CONFIG_XSCALE */

#endif /* _XSERVER_XSCALE_PRIV_H */
