/* SPDX-License-Identifier: MIT OR X11
 *
 * Unit tests for XScale rational coordinate math, clamping, and protocol layout.
 */
#undef NDEBUG

#include <assert.h>
#include <dix-config.h>
#include <stddef.h>

#include "xf86.h"
#include "xf86Crtc.h"
#include "xf86Modes.h"
#include "hw/xfree86/modes/xf86RandR12_priv.h"
#include "include/xscale_priv.h"
#include "hw/xfree86/modes/xf86Cursors_priv.h"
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

static void
xscale_cursor_test(void)
{
    CursorBits cursor = { .width = 24, .height = 32, .xhot = 3, .yhot = 11 };
    xf86CursorGeometry g = xf86ScaledCursor(&cursor, 64, 64, 5, 4);
    assert(g.width == 30 && g.height == 40);
    assert(g.hot_x == 4 && g.hot_y == 14);
    g = xf86ScaledCursor(&cursor, 64, 64, 3, 1);
    assert(g.width == 48 && g.height == 64);
    assert(g.hot_x == 6 && g.hot_y == 22);
    int x = 47, y = 63;
    assert(xf86CursorSourcePoint(&g, &x, &y) && x == 23 && y == 31);
    x = 48;
    assert(!xf86CursorSourcePoint(&g, &x, &y));
    cursor.width = 3;
    cursor.xhot = 2;
    g = xf86ScaledCursor(&cursor, 64, 64, 1, 2);
    x = 1;
    y = 0;
    assert(xf86CursorSourcePoint(&g, &x, &y) && x == 2);
}

#ifdef CONFIG_XSCALE
static xf86OutputStatus
test_detect(xf86OutputPtr output)
{
    return XF86OutputStatusConnected;
}

static DisplayModePtr
test_modes(xf86OutputPtr output)
{
    Bool first = output->possible_crtcs == 1;
    DisplayModePtr mode = xf86CVTMode(first ? 3840 : 2560, first ? 2160 : 1440,
                                       60, FALSE, FALSE);
    assert(mode);
    mode->type = M_T_DRIVER | M_T_PREFERRED;
    return mode;
}

static int
test_mode_valid(xf86OutputPtr output, DisplayModePtr mode)
{
    return MODE_OK;
}

/* Exercise the real Xorg probe, placement and CRTC selection, including a
 * framebuffer limit smaller than the sum of the two physical widths. */
static void
xscale_initial_configuration_test(void)
{
    const xf86OutputFuncsRec funcs = {
        .detect = test_detect, .get_modes = test_modes, .mode_valid = test_mode_valid
    };
    OptionInfoRec options[] = { { .token = -1 } };
    DispRec display = { 0 };
    DevUnion private;
    ScrnInfoRec scrn = { .display = &display, .privates = &private };
    xf86CrtcRec a = { .scrn = &scrn }, b = { .scrn = &scrn };
    xf86CrtcPtr crtcs[] = { &a, &b };
    char left_name[] = "left", right_name[] = "right";
    xf86OutputRec left = {
        .scrn = &scrn, .name = left_name, .options = options, .funcs = &funcs,
        .possible_crtcs = 1, .mm_width = 509, .mm_height = 286
    };
    xf86OutputRec right = {
        .scrn = &scrn, .name = right_name, .options = options, .funcs = &funcs,
        .possible_crtcs = 2, .mm_width = 543, .mm_height = 305
    };
    xf86OutputPtr outputs[] = { &left, &right };
    xf86CrtcConfigRec config = {
        .num_crtc = 2, .crtc = crtcs, .num_output = 2, .output = outputs,
        .compat_output = -1, .maxWidth = 4096, .maxHeight = 4096, .xscale_scanout = TRUE
    };
    int old_index = xf86CrtcConfigPrivateIndex;
    xf86CrtcConfigPrivateIndex = 0;
    private.ptr = &config;
    assert(xf86InitialConfiguration(&scrn, TRUE));
    assert(a.enabled && b.enabled && a.desiredX == 0 && b.desiredX == 1920);
    assert(a.desiredMode.HDisplay == 3840 && b.desiredMode.HDisplay == 2560);
    assert(a.scale_num == 2 && a.scale_den == 1);
    assert(b.scale_num == 5 && b.scale_den == 4);
    assert(scrn.virtualX == 3968 && scrn.virtualY == 1152);

    RROutputRec output = { .devPrivate = &right };
    RROutputPtr active = &output;
    RRCrtcRec rr = { .devPrivate = &b, .outputs = &active, .numOutputs = 1 };
    CARD16 num = 1, den = 1;
    b.mode = b.desiredMode;
    b.rotation = RR_Rotate_0;
    right.mm_width = 452;
    right.mm_height = 254;
    xf86ChooseCrtcScale(&rr, &num, &den);
    assert(num == 3 && den == 2);
    b.transformPresent = TRUE;
    xf86ChooseCrtcScale(&rr, &num, &den);
    assert(num == 1 && den == 1);
    b.transformPresent = FALSE;
    b.rotation = RR_Rotate_90;
    xf86ChooseCrtcScale(&rr, &num, &den);
    assert(num == 1 && den == 1);
    config.xscale_scanout = FALSE;
    b.rotation = RR_Rotate_0;
    xf86ChooseCrtcScale(&rr, &num, &den);
    assert(num == 1 && den == 1);

    for (int i = 0; i < 2; i++)
        while (outputs[i]->probed_modes)
            xf86DeleteMode(&outputs[i]->probed_modes, outputs[i]->probed_modes);
    while (scrn.modes)
        xf86DeleteMode(&scrn.modes, scrn.modes);
    free(config.options);
    xf86CrtcConfigPrivateIndex = old_index;
}

static void
xscale_policy_test(void)
{
    CARD16 n, d;

    assert(XScaleParseScale("  1.25 ", &n, &d) && n == 5 && d == 4);
    assert(XScaleParseScale("6/4", &n, &d) && n == 3 && d == 2);
    assert(XScaleParseScale("2", &n, &d) && n == 2 && d == 1);
    assert(XScaleParseScale(".25", &n, &d) && n == 1 && d == 4);
    assert(XScaleParseScale("8.0000", &n, &d) && n == 8 && d == 1);
    const char *invalid[] = { "", "0", "1/", "0/0", "1/0", "1.25junk",
                              "1/2x", "1e3", "2.0.1", "1/8", "8.1",
                              "65536/32768", "9999999999999999999999999" };
    for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
        assert(!XScaleParseScale(invalid[i], &n, &d));
        assert(n == 8 && d == 1);
    }

    XScaleChooseScale(1920, 1080, 509, 286, &n, &d);
    assert(n == 1 && d == 1);
    XScaleChooseScale(2560, 1440, 543, 305, &n, &d);
    assert(n == 5 && d == 4);
    XScaleChooseScale(2560, 1440, 452, 254, &n, &d);
    assert(n == 3 && d == 2);
    XScaleChooseScale(3840, 2160, 509, 286, &n, &d);
    assert(n == 2 && d == 1);
    XScaleChooseScale(1920, 1080, 254, 143, &n, &d);
    assert(n == 7 && d == 4);
    XScaleChooseScale(3840, 2160, 0, 0, &n, &d);
    assert(n == 1 && d == 1);
    XScaleChooseScale(3840, 2160, 509, 600, &n, &d);
    assert(n == 1 && d == 1);
    XScaleChooseScale(3840, 2160, 80, 45, &n, &d);
    assert(n == 1 && d == 1);
    XScaleChooseScale(1280, 720, 160, 90, &n, &d);
    assert(n == 1 && d == 1);
}
#endif

const testfunc_t*
xscale_test(void)
{
    static const testfunc_t testfuncs[] = {
        xscale_math_test,
        xscale_cursor_test,
#ifdef CONFIG_XSCALE
        xscale_policy_test,
        xscale_initial_configuration_test,
#endif
        NULL,
    };
    return testfuncs;
}
