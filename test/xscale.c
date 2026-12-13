/* SPDX-License-Identifier: MIT OR X11
 *
 * Unit tests for XScale rational coordinate math, clamping, and protocol layout.
 */
#undef NDEBUG

#include <assert.h>
#include <dix-config.h>
#include <stddef.h>

#include "include/xscale_priv.h"
#include "Xext/xscale/xscaleproto.h"
#include "tests.h"

_Static_assert(sizeof(xXScaleQueryVersionReq) == sz_xXScaleQueryVersionReq,
               "xXScaleQueryVersionReq size mismatch");
_Static_assert(sizeof(xXScaleQueryVersionReply) == sz_xXScaleQueryVersionReply,
               "xXScaleQueryVersionReply size mismatch");
_Static_assert(sizeof(xXScaleSetCrtcScaleReq) == sz_xXScaleSetCrtcScaleReq,
               "xXScaleSetCrtcScaleReq size mismatch");
_Static_assert(sizeof(xXScaleGetCrtcScaleReq) == sz_xXScaleGetCrtcScaleReq,
               "xXScaleGetCrtcScaleReq size mismatch");
_Static_assert(sizeof(xXScaleCrtcScaleReply) == sz_xXScaleCrtcScaleReply,
               "xXScaleCrtcScaleReply size mismatch");
_Static_assert(sizeof(xXScaleSelectInputReq) == sz_xXScaleSelectInputReq,
               "xXScaleSelectInputReq size mismatch");
_Static_assert(sizeof(xXScaleSetWindowModeReq) == sz_xXScaleSetWindowModeReq,
               "xXScaleSetWindowModeReq size mismatch");
_Static_assert(sizeof(xXScaleAckReply) == sz_xXScaleAckReply,
               "xXScaleAckReply size mismatch");
_Static_assert(sizeof(xXScaleSetClientScaleReq) == sz_xXScaleSetClientScaleReq,
               "xXScaleSetClientScaleReq size mismatch");
_Static_assert(sizeof(xXScaleRegisterCompositorReq) == sz_xXScaleRegisterCompositorReq,
               "xXScaleRegisterCompositorReq size mismatch");
_Static_assert(sizeof(xXScaleGetWindowInfoReq) == sz_xXScaleGetWindowInfoReq,
               "xXScaleGetWindowInfoReq size mismatch");
_Static_assert(sizeof(xXScaleGetWindowInfoReply) == sz_xXScaleGetWindowInfoReply,
               "xXScaleGetWindowInfoReply size mismatch");
_Static_assert(sizeof(xXScalePresentCrtcPixmapReq) == sz_xXScalePresentCrtcPixmapReq,
               "xXScalePresentCrtcPixmapReq size mismatch");
_Static_assert(sizeof(xXScalePresentCrtcPixmapReply) == sz_xXScalePresentCrtcPixmapReply,
               "xXScalePresentCrtcPixmapReply size mismatch");
_Static_assert(sizeof(xXScaleNotifyEvent) == sz_xXScaleNotifyEvent,
               "xXScaleNotifyEvent size mismatch");

static void
xscale_math_test(void)
{
    /* Identity and invalid/zero denominator guards */
    assert(XScaleRoundRatio(123, 1, 1) == 123);
    assert(XScaleRoundRatio(-45, 2, 2) == -45);
    assert(XScaleRoundRatio(77, 2, 0) == 77);
    assert(XScaleRoundRatio(77, 0, 2) == 77);

    /* Integer and fractional rounding (half-up for >= 0, half-down for < 0) */
    assert(XScaleRoundRatio(100, 2, 1) == 200);
    assert(XScaleRoundRatio(1, 3, 2) == 2);
    assert(XScaleRoundRatio(2, 3, 2) == 3);
    assert(XScaleRoundRatio(3, 3, 2) == 5);
    assert(XScaleRoundRatio(-1, 3, 2) == -2);
    assert(XScaleRoundRatio(-3, 3, 2) == -5);
    assert(XScaleRoundRatio(1920, 3, 2) == 2880);
    assert(XScaleRoundRatio(2560, 5, 4) == 3200);

    /* Dimension scaling & minimum 1 clamp */
    assert(XScaleScaleDim(0, 2, 1) == 0);
    assert(XScaleScaleDim(-10, 2, 1) == 0);
    assert(XScaleScaleDim(1, 1, 4) == 1);
    assert(XScaleScaleDim(400, 2, 1) == 800);
    assert(XScaleUnscaleDim(800, 2, 1) == 400);
    assert(XScaleScaleDim(2560, 3, 2) == 3840);
    assert(XScaleUnscaleDim(3840, 3, 2) == 2560);
    assert(XScaleUnscaleDim(1, 2, 1) == 1);

    /* NULL/fallback coordinate safety */
    int x = 15, y = 25;
    XScaleScaleClientPoint(NULL, &x, &y);
    assert(x == 15 && y == 25);
    XScaleUnscaleClientPoint(NULL, &x, &y);
    assert(x == 15 && y == 25);

    double wx = 0.0, wy = 0.0;
    XScaleRootToWindowCoords(NULL, 42.5, -3.25, &wx, &wy);
    assert(wx == 42.5 && wy == -3.25);

    int rx = 0, ry = 0;
    XScaleWindowToRootCoords(NULL, 12, 34, &rx, &ry);
    assert(rx == 12 && ry == 34);
    assert(XScaleIsEnabled(NULL) == FALSE);
    assert(XScaleIsScaledWindow(NULL) == FALSE);
}

const testfunc_t*
xscale_test(void)
{
    static const testfunc_t testfuncs[] = {
        xscale_math_test,
        NULL,
    };
    return testfuncs;
}
