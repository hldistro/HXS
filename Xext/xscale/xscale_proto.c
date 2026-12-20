/* SPDX-License-Identifier: MIT OR X11
 *
 * XScale extension protocol handlers.
 */
#include <dix-config.h>

#include <unistd.h>
#include <X11/Xmd.h>
#include <X11/Xproto.h>

#include "dix/dix_priv.h"
#include "dix/extension_priv.h"
#include "dix/request_priv.h"
#include "dix/resource_priv.h"
#include "dix/window_priv.h"
#include "include/dixstruct.h"
#include "include/extnsionst.h"
#include "include/os.h"
#include "os/client_priv.h"
#include "Xext/randr/randrstr_priv.h"
#include "Xext/xfixes/xfixes.h"

#include "xscale.h"

_Static_assert(sizeof(xXScaleQueryVersionReply) == 32, "reply size");
_Static_assert(sizeof(xXScaleCrtcScaleReply) == 32, "reply size");
_Static_assert(sizeof(xXScaleAckReply) == 32, "reply size");
_Static_assert(sizeof(xXScaleGetWindowInfoReply) == 32, "reply size");
_Static_assert(sizeof(xXScalePresentCrtcPixmapReply) == 32, "reply size");
_Static_assert(sizeof(xXScaleNotifyEvent) == 32, "event size");

int XScaleEventBase = 0;
int XScaleErrorBase = 0;

static void
xscale_swap_notify_event(xXScaleNotifyEvent *from, xXScaleNotifyEvent *to)
{
    *to = *from;
    swaps(&to->sequenceNumber);
    swapl(&to->window);
    swapl(&to->crtc);
    swaps(&to->scaleNum);
    swaps(&to->scaleDen);
    swaps(&to->backingW);
    swaps(&to->backingH);
    swaps(&to->logicalW);
    swaps(&to->logicalH);
    swaps(&to->logicalX);
    swaps(&to->logicalY);
}

static int
ProcXScaleQueryVersion(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleQueryVersionReq);
    X_REQUEST_FIELD_CARD16(majorVersion);
    X_REQUEST_FIELD_CARD16(minorVersion);

    xXScaleQueryVersionReply reply = {
        .majorVersion = XSCALE_MAJOR_VERSION,
        .minorVersion = (stuff->majorVersion < XSCALE_MAJOR_VERSION)
            ? stuff->minorVersion
            : XSCALE_MINOR_VERSION,
    };
    X_REPLY_FIELD_CARD16(majorVersion);
    X_REPLY_FIELD_CARD16(minorVersion);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static void
xscale_fill_crtc_reply(RRCrtcPtr crtc, xXScaleCrtcScaleReply *reply, CARD8 status)
{
    int phys_w = 0, phys_h = 0;
    BoxRec lbox;
    CARD16 num = 1, den = 1;

    XScaleGetCrtcScale(crtc, &num, &den);
    XScaleGetCrtcLogicalRect(crtc, &lbox);
    if (crtc->mode)
        RRCrtcGetPhysicalScanoutSize(crtc, &phys_w, &phys_h);

    reply->status = status;
    reply->num = num;
    reply->den = den;
    reply->logicalX = (INT16) lbox.x1;
    reply->logicalY = (INT16) lbox.y1;
    reply->logicalW = (CARD16) (lbox.x2 - lbox.x1);
    reply->logicalH = (CARD16) (lbox.y2 - lbox.y1);
    reply->physW = (CARD16) phys_w;
    reply->physH = (CARD16) phys_h;
}

static int
ProcXScaleSetCrtcScale(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleSetCrtcScaleReq);
    X_REQUEST_FIELD_CARD32(crtc);
    X_REQUEST_FIELD_CARD16(num);
    X_REQUEST_FIELD_CARD16(den);

    RRCrtcPtr crtc;
    VERIFY_RR_CRTC(stuff->crtc, crtc, DixSetAttrAccess);

    if (stuff->num == 0 || stuff->den == 0)
        return BadValue;

    Bool ok = XScaleSetCrtcScale(crtc, stuff->num, stuff->den);
    if (!ok)
        return BadValue;

    xXScaleCrtcScaleReply reply = { 0 };
    xscale_fill_crtc_reply(crtc, &reply, Success);
    X_REPLY_FIELD_CARD16(num);
    X_REPLY_FIELD_CARD16(den);
    X_REPLY_FIELD_CARD16(logicalX);
    X_REPLY_FIELD_CARD16(logicalY);
    X_REPLY_FIELD_CARD16(logicalW);
    X_REPLY_FIELD_CARD16(logicalH);
    X_REPLY_FIELD_CARD16(physW);
    X_REPLY_FIELD_CARD16(physH);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScaleGetCrtcScale(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleGetCrtcScaleReq);
    X_REQUEST_FIELD_CARD32(crtc);

    RRCrtcPtr crtc;
    VERIFY_RR_CRTC(stuff->crtc, crtc, DixGetAttrAccess);

    xXScaleCrtcScaleReply reply = { 0 };
    xscale_fill_crtc_reply(crtc, &reply, Success);
    X_REPLY_FIELD_CARD16(num);
    X_REPLY_FIELD_CARD16(den);
    X_REPLY_FIELD_CARD16(logicalX);
    X_REPLY_FIELD_CARD16(logicalY);
    X_REPLY_FIELD_CARD16(logicalW);
    X_REPLY_FIELD_CARD16(logicalH);
    X_REPLY_FIELD_CARD16(physW);
    X_REPLY_FIELD_CARD16(physH);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScaleSelectInput(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleSelectInputReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(mask);

    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixReceiveAccess);
    if (rc != Success)
        return rc;

    if (stuff->mask & ~XScaleNotifyMask)
        return BadValue;

    return XScaleAddSubscriber(client, pWin, stuff->mask);
}

static int
ProcXScaleSetWindowMode(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleSetWindowModeReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD16(fixedNum);
    X_REQUEST_FIELD_CARD16(fixedDen);

    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    if (stuff->mode > XSCALE_MODE_AWARE)
        return BadValue;

    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    if (!sw)
        return BadImplementation;

    XScaleEnsureWindowLogicalInit(pWin);
    sw->mode = stuff->mode;

    if (stuff->mode == XSCALE_MODE_LEGACY_1X) {
        sw->auto_scale = FALSE;
        sw->scale_num = 1;
        sw->scale_den = 1;
        XScaleApplyBackingSize(pWin);
    } else if (stuff->fixedNum == 0 && stuff->fixedDen == 0) {
        sw->auto_scale = (stuff->mode == XSCALE_MODE_AWARE);
        if (sw->auto_scale)
            XScaleUpdateWindowScaleForPosition(pWin);
    } else {
        if (stuff->fixedNum == 0 || stuff->fixedDen == 0)
            return BadValue;
        if ((uint32_t) stuff->fixedNum * 4 < (uint32_t) stuff->fixedDen ||
            (uint32_t) stuff->fixedNum > (uint32_t) stuff->fixedDen * 8)
            return BadValue;
        sw->auto_scale = FALSE;
        CARD16 a = stuff->fixedNum, b = stuff->fixedDen;
        while (b != 0) {
            CARD16 t = a % b;
            a = b;
            b = t;
        }
        sw->scale_num = stuff->fixedNum / (a ? a : 1);
        sw->scale_den = stuff->fixedDen / (a ? a : 1);
        XScaleApplyBackingSize(pWin);
    }

    xXScaleAckReply reply = {
        .status = Success,
        .scaleNum = sw->scale_num,
        .scaleDen = sw->scale_den,
        .backingW = pWin->drawable.width,
        .backingH = pWin->drawable.height,
        .mode = sw->mode,
        .autoScale = sw->auto_scale ? 1 : 0,
    };
    X_REPLY_FIELD_CARD16(scaleNum);
    X_REPLY_FIELD_CARD16(scaleDen);
    X_REPLY_FIELD_CARD16(backingW);
    X_REPLY_FIELD_CARD16(backingH);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScaleSetClientScale(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleSetClientScaleReq);
    X_REQUEST_FIELD_CARD32(target);
    X_REQUEST_FIELD_CARD16(num);
    X_REQUEST_FIELD_CARD16(den);

    if (stuff->num == 0 || stuff->den == 0)
        return BadValue;
    if ((uint32_t) stuff->num * 4 < (uint32_t) stuff->den ||
        (uint32_t) stuff->num > (uint32_t) stuff->den * 8)
        return BadValue;

    ClientPtr targetClient = client;
    if (stuff->target != None) {
        WindowPtr pWin;
        int rc = dixLookupWindow(&pWin, stuff->target, client, DixSetAttrAccess);
        if (rc != Success)
            return rc;
        targetClient = dixClientForWindow(pWin);
    }

    ScaleClientPtr sc = XScaleGetClientPriv(targetClient);
    if (!sc)
        return BadImplementation;

    sc->virt_num = stuff->num;
    sc->virt_den = stuff->den;

    for (int s = 0; s < screenInfo.numScreens; s++) {
        ScreenPtr pScreen = screenInfo.screens[s];
        if (!pScreen || !pScreen->root)
            continue;
        for (WindowPtr pWin = pScreen->root->firstChild; pWin; pWin = pWin->nextSib) {
            if (dixClientForWindow(pWin) != targetClient)
                continue;
            ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
            if (!sw)
                continue;
            XScaleEnsureWindowLogicalInit(pWin);
            sw->mode = (stuff->num == stuff->den)
                ? XSCALE_MODE_LEGACY_1X
                : XSCALE_MODE_CLIENT_VIRT;
            sw->auto_scale = FALSE;
            sw->scale_num = stuff->num;
            sw->scale_den = stuff->den;
            XScaleApplyBackingSize(pWin);
        }
    }

    xXScaleAckReply reply = {
        .status = Success,
        .scaleNum = sc->virt_num,
        .scaleDen = sc->virt_den,
        .mode = (sc->virt_num == sc->virt_den)
            ? XSCALE_MODE_LEGACY_1X
            : XSCALE_MODE_CLIENT_VIRT,
    };
    X_REPLY_FIELD_CARD16(scaleNum);
    X_REPLY_FIELD_CARD16(scaleDen);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScaleRegisterCompositor(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleRegisterCompositorReq);
    X_REQUEST_FIELD_CARD32(window);

    WindowPtr pRoot;
    int rc = dixLookupWindow(&pRoot, stuff->window, client, DixManageAccess);
    if (rc != Success)
        return rc;
    if (pRoot->parent != NULL)
        return BadMatch;

    if (!XScaleRegisterCompositor(client, pRoot, stuff->enable != 0))
        return BadAccess;

    xXScaleAckReply reply = {
        .status = Success,
        .scaleNum = 1,
        .scaleDen = 1,
    };
    X_REPLY_FIELD_CARD16(scaleNum);
    X_REPLY_FIELD_CARD16(scaleDen);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScaleGetWindowInfo(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScaleGetWindowInfoReq);
    X_REQUEST_FIELD_CARD32(window);

    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, stuff->window, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    ScaleWindowPtr sw = XScaleGetWindowPriv(pWin);
    int lx = 0, ly = 0, lw = 0, lh = 0;
    CARD16 snum = 1, sden = 1;

    XScaleGetWindowLogicalRect(pWin, &lx, &ly, &lw, &lh);
    XScaleGetWindowScale(pWin, &snum, &sden);

    xXScaleGetWindowInfoReply reply = {
        .mode = sw ? sw->mode : XSCALE_MODE_LEGACY_1X,
        .logicalX = (INT16) lx,
        .logicalY = (INT16) ly,
        .logicalW = (CARD16) lw,
        .logicalH = (CARD16) lh,
        .backingW = pWin->drawable.width,
        .backingH = pWin->drawable.height,
        .scaleNum = snum,
        .scaleDen = sden,
        .redirectActive = (pWin->redirectDraw != RedirectDrawNone) ? 1 : 0,
        .autoScale = (sw && sw->auto_scale) ? 1 : 0,
    };
    X_REPLY_FIELD_CARD16(logicalX);
    X_REPLY_FIELD_CARD16(logicalY);
    X_REPLY_FIELD_CARD16(logicalW);
    X_REPLY_FIELD_CARD16(logicalH);
    X_REPLY_FIELD_CARD16(backingW);
    X_REPLY_FIELD_CARD16(backingH);
    X_REPLY_FIELD_CARD16(scaleNum);
    X_REPLY_FIELD_CARD16(scaleDen);
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScalePresentCrtcPixmap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXScalePresentCrtcPixmapReq);
    X_REQUEST_FIELD_CARD32(crtc);
    X_REQUEST_FIELD_CARD32(pixmap);
    X_REQUEST_FIELD_CARD32(damage);
    X_REQUEST_FIELD_CARD32(targetMscLo);
    X_REQUEST_FIELD_CARD32(targetMscHi);
    X_REQUEST_FIELD_CARD32(flags);

    RRCrtcPtr crtc;
    VERIFY_RR_CRTC(stuff->crtc, crtc, DixWriteAccess);

    PixmapPtr pixmap;
    int rc = dixLookupResourceByType((void **) &pixmap, stuff->pixmap,
                                     X11_RESTYPE_PIXMAP, client, DixReadAccess);
    if (rc != Success)
        return rc;

    RegionPtr damage = NULL;
    VERIFY_REGION_OR_NONE(damage, stuff->damage, client, DixReadAccess);

    int in_fence_fd = -1;
    if (stuff->flags & XSCALE_PRESENT_FLAG_IN_FENCE) {
        in_fence_fd = ReadFdFromClient(client);
        if (in_fence_fd < 0)
            return BadValue;
    }

    int out_fence_fd = -1;
    CARD64 target_msc = ((CARD64) stuff->targetMscHi << 32) | stuff->targetMscLo;
    rc = XScaleDispatchPresentCrtcPixmap(client, crtc, pixmap, damage,
                                         in_fence_fd, target_msc, &out_fence_fd);
    if (in_fence_fd >= 0)
        close(in_fence_fd);

    if (rc != Success) {
        if (out_fence_fd >= 0)
            close(out_fence_fd);
        return rc;
    }

    CARD8 has_release = 0;
    if (out_fence_fd >= 0) {
        if (WriteFdToClient(client, out_fence_fd, TRUE) == 0)
            has_release = 1;
        else
            close(out_fence_fd);
    }

    xXScalePresentCrtcPixmapReply reply = {
        .status = Success,
        .hasReleaseFence = has_release,
    };
    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXScaleDispatch(ClientPtr client)
{
    REQUEST(xReq);
    switch (stuff->data) {
    case X_XScaleQueryVersion:
        return ProcXScaleQueryVersion(client);
    case X_XScaleSetCrtcScale:
        return ProcXScaleSetCrtcScale(client);
    case X_XScaleGetCrtcScale:
        return ProcXScaleGetCrtcScale(client);
    case X_XScaleSelectInput:
        return ProcXScaleSelectInput(client);
    case X_XScaleSetWindowMode:
        return ProcXScaleSetWindowMode(client);
    case X_XScaleSetClientScale:
        return ProcXScaleSetClientScale(client);
    case X_XScaleRegisterCompositor:
        return ProcXScaleRegisterCompositor(client);
    case X_XScaleGetWindowInfo:
        return ProcXScaleGetWindowInfo(client);
    case X_XScalePresentCrtcPixmap:
        return ProcXScalePresentCrtcPixmap(client);
    default:
        return BadRequest;
    }
}

void
XScaleProtoExtensionInit(void)
{
    ExtensionEntry *extEntry = AddExtension(XSCALE_EXTENSION_NAME,
                                            XScaleNumberEvents,
                                            XScaleNumberErrors,
                                            ProcXScaleDispatch,
                                            ProcXScaleDispatch,
                                            NULL,
                                            StandardMinorOpcode);
    if (!extEntry)
        return;

    XScaleEventBase = extEntry->eventBase;
    XScaleErrorBase = extEntry->errorBase;
    EventSwapVector[XScaleEventBase + XScaleNotify] =
        (EventSwapPtr) xscale_swap_notify_event;
}
