/* SPDX-License-Identifier: MIT OR X11
 *
 * Exercise the wire protocol on a private Xvfb with two RandR outputs.
 * The client and the window manager deliberately use different connections.
 */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>
#include <xcb/randr.h>
#include <xcb/xcbext.h>
#ifdef TEST_RENDER
#include <xcb/render.h>
#endif

#ifdef TEST_SHM
#include <xcb/shm.h>
#endif
#ifdef TEST_PRESENT
#include <xcb/present.h>
#endif
#ifdef TEST_XI2
#include <xcb/shape.h>
#include <xcb/xinput.h>
#endif
#ifdef TEST_COMPOSITE
#include <xcb/composite.h>
#endif

#include "Xext/xscale/xscaleproto.h"

static xcb_extension_t xscale = { XSCALE_EXTENSION_NAME, 0 };
static xcb_connection_t *app, *wm;
static int compositor_fd = -1;
static xcb_window_t root;
static xcb_randr_crtc_t crtcs[4];
static xcb_randr_output_t outputs[4];
static xcb_randr_mode_t mode;
static uint8_t notify;

static void
check(xcb_connection_t *c, xcb_void_cookie_t cookie)
{
    xcb_generic_error_t *error = xcb_request_check(c, cookie);

    if (error) {
        fprintf(stderr, "X error %u in %u.%u\n", error->error_code,
                error->major_code, error->minor_code);
        exit(1);
    }
    assert(!xcb_connection_has_error(c));
}

static unsigned int
request(xcb_connection_t *c, int op, void *data, size_t size)
{
    xcb_protocol_request_t req = {
        .count = 1, .ext = &xscale, .opcode = op,
        .isvoid = op == X_XScaleSelectInput
    };
    struct iovec parts[3] = { [2] = { data, size } };

    assert(size % 4 == 0);
    int flags = XCB_REQUEST_CHECKED;
#ifdef TEST_FDS
    if (op == X_XScalePresentCrtcPixmap &&
        (((xXScalePresentCrtcPixmapReq *) data)->flags & XSCALE_PRESENT_FLAG_OUT_FENCE))
        flags |= XCB_REQUEST_REPLY_FDS;
#endif
    return xcb_send_request(c, flags, &parts[2], &req);
}

static void *
reply(xcb_connection_t *c, int op, void *data, size_t size)
{
    xcb_generic_error_t *error = NULL;
    unsigned int sequence = request(c, op, data, size);
    void *result = xcb_wait_for_reply(c, sequence, &error);

    if (!result || error) {
        fprintf(stderr, "XScale request %u failed (error %u, connection %d)\n",
                op, error ? error->error_code : 0, xcb_connection_has_error(c));
        exit(1);
    }
    return result;
}

#define REPLY(c, op, req) reply(c, X_XScale##op, &(req), sizeof(req))

static void
set_output(int i, int x, int y, int enabled)
{
    xcb_randr_set_crtc_config_cookie_t cookie =
        xcb_randr_set_crtc_config(wm, crtcs[i], XCB_CURRENT_TIME,
                                  XCB_CURRENT_TIME, x, y, enabled ? mode : 0,
                                  XCB_RANDR_ROTATION_ROTATE_0,
                                  enabled, enabled ? &outputs[i] : NULL);
    xcb_randr_set_crtc_config_reply_t *r =
        xcb_randr_set_crtc_config_reply(wm, cookie, NULL);

    assert(r && r->status == XCB_RANDR_SET_CONFIG_SUCCESS);
    free(r);
}

static void
setup(char **fds, int enabled)
{
    app = fds ? xcb_connect_to_fd(atoi(fds[0]), NULL) : xcb_connect(NULL, NULL);
    wm = fds ? xcb_connect_to_fd(atoi(fds[1]), NULL) : xcb_connect(NULL, NULL);
    if (fds)
        compositor_fd = atoi(fds[2]);
    assert(!xcb_connection_has_error(app) && !xcb_connection_has_error(wm));
    root = xcb_setup_roots_iterator(xcb_get_setup(app)).data->root;
    const xcb_query_extension_reply_t *extension = xcb_get_extension_data(app, &xscale);
    assert(extension && extension->present == enabled);
    notify = extension->first_event + XScaleNotify;
    xcb_randr_get_screen_resources_current_reply_t *r =
        xcb_randr_get_screen_resources_current_reply(wm,
            xcb_randr_get_screen_resources_current(wm, root), NULL);
    assert(r && (r->num_crtcs == 2 || r->num_crtcs == 4) &&
           r->num_outputs == r->num_crtcs && r->num_modes);
    int count = r->num_crtcs;
    memcpy(crtcs, xcb_randr_get_screen_resources_current_crtcs(r), count * sizeof(*crtcs));
    memcpy(outputs, xcb_randr_get_screen_resources_current_outputs(r), count * sizeof(*outputs));
    mode = xcb_randr_get_screen_resources_current_modes(r)[0].id;
    free(r);
    for (int i = 1; i < count; i++) {
        check(wm, xcb_randr_add_output_mode_checked(wm, outputs[i], mode));
        set_output(i, (i % 2) * 1920, (i / 2) * 1080, 1);
    }
}

#if defined(TEST_COMPOSITE) || defined(TEST_PRESENT)
static xcb_connection_t *
connect_compositor(void)
{
    xcb_connection_t *cm = compositor_fd >= 0 ?
        xcb_connect_to_fd(compositor_fd, NULL) : xcb_connect(NULL, NULL);
    assert(!xcb_connection_has_error(cm));
    return cm;
}
#endif

static void
scale(int i, int num, int den)
{
    xXScaleSetCrtcScaleReq req = { .crtc = crtcs[i], .num = num, .den = den };
    xXScaleCrtcScaleReply *r = REPLY(wm, SetCrtcScale, req);

    assert(r->num * den == r->den * num);
    assert(r->physW == 1920 && r->physH == 1080);
    assert(r->logicalW == (1920 * den + num / 2) / num);
    assert(r->logicalH == (1080 * den + num / 2) / num);
    free(r);
}

static void
geometry(xcb_connection_t *c, xcb_window_t w, int x, int y, int width, int height)
{
    xcb_get_geometry_reply_t *r = xcb_get_geometry_reply(c, xcb_get_geometry(c, w), NULL);

    assert(r);
    assert(r->x == x && r->y == y);
    assert(r->width == width && r->height == height);
    free(r);
}

static void
monitor(int i, int x, int y, int width, int height)
{
    xcb_randr_get_crtc_info_reply_t *r = xcb_randr_get_crtc_info_reply(wm,
        xcb_randr_get_crtc_info(wm, crtcs[i], XCB_CURRENT_TIME), NULL);

    assert(r && r->mode == mode);
    if (r->x != x || r->y != y || r->width != width || r->height != height)
        fprintf(stderr, "CRTC %d has %ux%u%+d%+d, expected %dx%d%+d%+d\n",
                i, r->width, r->height, r->x, r->y, width, height, x, y);
    assert(r->x == x && r->y == y && r->width == width && r->height == height);
    free(r);
    xcb_randr_get_monitors_reply_t *list = xcb_randr_get_monitors_reply(wm,
        xcb_randr_get_monitors(wm, root, 1), NULL);
    assert(list);
    int found = 0;
    for (xcb_randr_monitor_info_iterator_t it = xcb_randr_get_monitors_monitors_iterator(list);
         it.rem; xcb_randr_monitor_info_next(&it)) {
        xcb_randr_monitor_info_t *m = it.data;
        if (m->nOutput && xcb_randr_monitor_info_outputs(m)[0] == outputs[i]) {
            assert(m->x == x && m->y == y && m->width == width && m->height == height);
            found++;
        }
    }
    assert(found == 1);
    free(list);
}

static xcb_window_t
window(xcb_connection_t *c, xcb_window_t parent, int x, int y, int width, int height)
{
    xcb_window_t w = xcb_generate_id(c);
    uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;

    check(c, xcb_create_window_checked(c, XCB_COPY_FROM_PARENT, w, parent,
        x, y, width, height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
        XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask));
    check(c, xcb_map_window_checked(c, w));
    return w;
}

static void
automatic(xcb_window_t w)
{
    xXScaleSelectInputReq select = { .window = w, .mask = XScaleNotifyMask };
    xcb_void_cookie_t cookie = {
        request(app, X_XScaleSelectInput, &select, sizeof(select))
    };
    check(app, cookie);
    xXScaleSetWindowModeReq req = { .window = w, .mode = XSCALE_MODE_AWARE };
    xXScaleAckReply *r = REPLY(app, SetWindowMode, req);
    assert(r->autoScale && r->mode == XSCALE_MODE_AWARE);
    free(r);
}

static void
expect_window(xcb_window_t w, int num, int den, int width, int height)
{
    xXScaleGetWindowInfoReq req = { .window = w };
    xXScaleGetWindowInfoReply *r = REPLY(app, GetWindowInfo, req);
    assert(r->mode == XSCALE_MODE_AWARE && r->autoScale);
    if (r->scaleNum != num || r->scaleDen != den)
        fprintf(stderr, "Window 0x%x has scale %u/%u, expected %d/%d\n",
                w, r->scaleNum, r->scaleDen, num, den);
    assert(r->scaleNum == num && r->scaleDen == den);
    assert(r->logicalW == width && r->logicalH == height);
    assert(r->backingW == (width * num + den / 2) / den);
    assert(r->backingH == (height * num + den / 2) / den);
    geometry(app, w, r->logicalX, r->logicalY, r->backingW, r->backingH);
    geometry(wm, w, r->logicalX, r->logicalY, width, height);
    free(r);
}

static void
expect_events(xcb_connection_t *c, xcb_window_t w, int width, int height,
              int configs, int scales)
{
    xcb_generic_event_t *ev;

    while ((ev = xcb_poll_for_event(c))) {
        assert(ev->response_type);
        if (ev->response_type == XCB_CONFIGURE_NOTIFY) {
            xcb_configure_notify_event_t *e = (void *) ev;
            if (e->window == w) {
                assert(e->width == width && e->height == height);
                configs--;
            }
        } else if (ev->response_type == notify) {
            xXScaleNotifyEvent *e = (void *) ev;
            assert(e->window == w && e->backingW == width && e->backingH == height);
            scales--;
        }
        free(ev);
    }
    assert(configs == 0 && scales == 0);
}

static void
move(xcb_connection_t *c, xcb_window_t w, int x, int y)
{
    uint32_t values[] = { x, y };
    check(c, xcb_configure_window_checked(c, w,
        XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, values));
}

static void
resize(xcb_connection_t *c, xcb_window_t w, int width, int height)
{
    uint32_t values[] = { width, height };
    check(c, xcb_configure_window_checked(c, w,
        XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, values));
}

static void
grid(void)
{
    /* Keep shared row/column origins aligned. Shrinking the top left
     * monitor alone must not move its two neighbours over one another. */
    scale(0, 2, 1);
    monitor(1, 1920, 0, 1920, 1080);
    monitor(2, 0, 1080, 1920, 1080);
    scale(2, 3, 2);
    scale(1, 5, 4);
    monitor(0, 0, 0, 960, 540);
    monitor(1, 1280, 0, 1536, 864);
    monitor(2, 0, 864, 1280, 720);
    monitor(3, 1280, 864, 1920, 1080);
    geometry(wm, root, 0, 0, 3200, 1944);
    scale(3, 2, 1);
    geometry(wm, root, 0, 0, 2816, 1584);
    scale(0, 1, 1);
    monitor(1, 1920, 0, 1536, 864);
    monitor(2, 0, 1080, 1280, 720);
    monitor(3, 1920, 1080, 960, 540);
    for (int i = 1; i < 4; i++)
        scale(i, 1, 1);
    geometry(wm, root, 0, 0, 3840, 2160);
}

static void
layout(void)
{
    scale(0, 2, 1);
    monitor(0, 0, 0, 960, 540);
    monitor(1, 960, 0, 1920, 1080);
    geometry(wm, root, 0, 0, 2880, 1080);
    scale(1, 5, 4);
    scale(0, 3, 2);
    monitor(1, 1280, 0, 1536, 864);
    geometry(wm, root, 0, 0, 2816, 864);
    scale(0, 5, 4);
    scale(1, 2, 1);
    monitor(0, 0, 0, 1536, 864);
    monitor(1, 1536, 0, 960, 540);
    geometry(wm, root, 0, 0, 2496, 864);
    scale(1, 1, 1);
    scale(0, 1, 1);
    monitor(1, 1920, 0, 1920, 1080);
    geometry(wm, root, 0, 0, 3840, 1080);
    check(wm, xcb_randr_set_screen_size_checked(wm, root, 3840, 2160, 1016, 572));
    set_output(1, 0, 1080, 1);
    scale(0, 3, 2);
    monitor(1, 0, 720, 1920, 1080);
    geometry(wm, root, 0, 0, 1920, 1800);
}

static void
configure(void)
{
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    expect_window(w, 2, 1, 400, 200);
    expect_events(app, w, 800, 400, 0, 1);
    uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    check(wm, xcb_change_window_attributes_checked(wm, w, XCB_CW_EVENT_MASK, &mask));
    resize(app, w, 1000, 500);
    expect_window(w, 2, 1, 500, 250);
    expect_events(app, w, 1000, 500, 1, 0);
    expect_events(wm, w, 500, 250, 1, 0);
    move(wm, w, 100, 50);
    expect_window(w, 1, 1, 500, 250);
    expect_events(app, w, 500, 250, 1, 1);
    move(wm, w, 2000, 50);
    expect_window(w, 2, 1, 500, 250);
    expect_events(app, w, 1000, 500, 1, 1);
    scale(1, 3, 2);
    expect_window(w, 3, 2, 500, 250);
    expect_events(app, w, 750, 375, 0, 1);
    resize(wm, w, 421, 221);
    expect_window(w, 3, 2, 421, 221);
    expect_events(app, w, 632, 332, 1, 0);

    /* Two different logical sizes can share the same backing below 1x. */
    xXScaleSetWindowModeReq req = {
        .window = w, .mode = XSCALE_MODE_AWARE, .fixedNum = 1, .fixedDen = 2
    };
    free(REPLY(app, SetWindowMode, req));
    geometry(app, w, 2000, 50, 211, 111);
    resize(wm, w, 422, 222);
    geometry(app, w, 2000, 50, 211, 111);
    geometry(wm, w, 2000, 50, 422, 222);
}

static void
reparent(void)
{
    scale(1, 3, 2);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    xcb_window_t frame = window(wm, root, 1980, 20, 440, 250);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 20, 30));
    expect_window(w, 3, 2, 400, 200);
    move(wm, frame, 100, 20);
    expect_window(w, 1, 1, 400, 200);
    move(wm, frame, 1980, 20);
    expect_window(w, 3, 2, 400, 200);
    scale(1, 2, 1);
    expect_window(w, 2, 1, 400, 200);
    check(wm, xcb_reparent_window_checked(wm, w, root, 2000, 50));
    expect_window(w, 2, 1, 400, 200);
}

static void
query_pointer(xcb_connection_t *c, xcb_window_t w, int rx, int ry, int x, int y,
              xcb_window_t child)
{
    xcb_query_pointer_reply_t *r =
        xcb_query_pointer_reply(c, xcb_query_pointer(c, w), NULL);
    assert(r && r->same_screen);
    if (r->root_x != rx || r->root_y != ry || r->win_x != x || r->win_y != y ||
        r->child != child)
        fprintf(stderr, "Pointer on %#x at %d,%d (%d,%d) child %#x, expected "
                "%d,%d (%d,%d) child %#x\n", w, r->root_x, r->root_y,
                r->win_x, r->win_y, r->child, rx, ry, x, y, child);
    assert(r->root_x == rx && r->root_y == ry);
    assert(r->win_x == x && r->win_y == y && r->child == child);
    free(r);
}

static void
translate(xcb_window_t from, xcb_window_t to, int x, int y, int dx, int dy,
          xcb_window_t child)
{
    xcb_translate_coordinates_reply_t *r = xcb_translate_coordinates_reply(app,
        xcb_translate_coordinates(app, from, to, x, y), NULL);
    assert(r && r->same_screen);
    assert(r->dst_x == dx && r->dst_y == dy && r->child == child);
    free(r);
}

static void
window_manager(void)
{
    uint32_t events = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY;
    check(wm, xcb_change_window_attributes_checked(wm, root, XCB_CW_EVENT_MASK, &events));
    xXScaleSetClientScaleReq req = { .num = 3, .den = 2 };
    free(REPLY(app, SetClientScale, req));
    xcb_window_t w = window(app, root, 3000, 60, 600, 300);
    xcb_generic_event_t *ev = xcb_wait_for_event(wm);
    assert(ev && ev->response_type == XCB_CREATE_NOTIFY);
    xcb_create_notify_event_t *created = (void *) ev;
    assert(created->window == w && created->x == 2000 && created->y == 40);
    assert(created->width == 400 && created->height == 200);
    free(ev);
    ev = xcb_wait_for_event(wm);
    assert(ev && ev->response_type == XCB_MAP_NOTIFY);
    free(ev);
    events |= XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
    check(wm, xcb_change_window_attributes_checked(wm, root, XCB_CW_EVENT_MASK, &events));
    resize(app, w, 630, 330);
    ev = xcb_wait_for_event(wm);
    assert(ev && ev->response_type == XCB_CONFIGURE_REQUEST);
    xcb_configure_request_event_t *requested = (void *) ev;
    assert(requested->width == 420 && requested->height == 220);
    resize(wm, w, requested->width, requested->height);
    free(ev);
    geometry(app, w, 3000, 60, 630, 330);
    expect_events(app, w, 630, 330, 1, 0);
    expect_events(wm, w, 420, 220, 1, 0);

    /* ICCCM synthetic position is relative to the root, even in a frame. */
    xcb_window_t frame = window(wm, root, 1990, 10, 440, 260);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 10, 30));
    xcb_configure_notify_event_t event = {
        .response_type = XCB_CONFIGURE_NOTIFY, .window = w, .event = w,
        .x = 2000, .y = 40, .width = 420, .height = 220
    };
    xcb_generic_event_t wire = { 0 };
    memcpy(&wire, &event, sizeof(event));
    check(wm, xcb_send_event_checked(wm, 0, w, XCB_EVENT_MASK_STRUCTURE_NOTIFY,
                                     (const char *) &wire));
    for (;;) {
        ev = xcb_wait_for_event(app);
        assert(ev && ev->response_type);
        if (ev->response_type == (XCB_CONFIGURE_NOTIFY | 0x80))
            break;
        free(ev);
    }
    xcb_configure_notify_event_t *synthetic = (void *) ev;
    assert(synthetic->x == 3000 && synthetic->y == 60);
    assert(synthetic->width == 630 && synthetic->height == 330);
    free(ev);

    /* An unmodified client only learns about a new backing via core X11. */
    req.target = w;
    req.num = req.den = 1;
    free(REPLY(wm, SetClientScale, req));
    geometry(app, w, 10, 30, 420, 220);
    expect_events(app, w, 420, 220, 1, 0);
    req.num = 2;
    free(REPLY(wm, SetClientScale, req));
    geometry(app, w, 20, 60, 840, 440);
    expect_events(app, w, 840, 440, 1, 0);
}

static void
grab(xcb_window_t w, xcb_window_t confine)
{
    xcb_grab_pointer_reply_t *r = xcb_grab_pointer_reply(app,
        xcb_grab_pointer(app, 0, w, XCB_EVENT_MASK_POINTER_MOTION, XCB_GRAB_MODE_ASYNC,
                         XCB_GRAB_MODE_ASYNC, confine, XCB_NONE, XCB_CURRENT_TIME), NULL);
    assert(r && r->status == XCB_GRAB_STATUS_SUCCESS);
    free(r);
}

static void
grab_test(void)
{
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    xcb_window_t sub = window(app, w, 300, 90, 120, 60);
    grab(w, XCB_NONE);
    check(wm, xcb_warp_pointer_checked(wm, XCB_NONE, root, 0, 0, 0, 0, 1910, 30));
    query_pointer(app, w, 1910, 30, -180, -40, XCB_NONE);
    int motion = 0;
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_event(app))) {
        if (ev->response_type == XCB_MOTION_NOTIFY) {
            xcb_motion_notify_event_t *m = (void *) ev;
            assert(m->event == w && m->root_x == 1910 && m->root_y == 30);
            assert(m->event_x == -180 && m->event_y == -40);
            motion++;
        }
        free(ev);
    }
    assert(motion);
    check(app, xcb_ungrab_pointer_checked(app, XCB_CURRENT_TIME));

    grab(w, w);
    check(wm, xcb_warp_pointer_checked(wm, XCB_NONE, root, 0, 0, 0, 0, 2700, 500));
    query_pointer(app, w, 2399, 249, 798, 398, XCB_NONE);
    check(app, xcb_ungrab_pointer_checked(app, XCB_CURRENT_TIME));

    grab(w, sub);
    check(wm, xcb_warp_pointer_checked(wm, XCB_NONE, root, 0, 0, 0, 0, 1900, 5));
    query_pointer(app, sub, 2150, 95, 0, 0, XCB_NONE);
    scale(1, 3, 2);
    check(wm, xcb_warp_pointer_checked(wm, XCB_NONE, root, 0, 0, 0, 0, 2700, 500));
    query_pointer(app, sub, 2279, 149, 119, 59, XCB_NONE);
    check(app, xcb_ungrab_pointer_checked(app, XCB_CURRENT_TIME));
}

static void
virtual_client(void)
{
    scale(1, 3, 2);
    xXScaleSetClientScaleReq req = { .num = 6, .den = 4 };
    free(REPLY(app, SetClientScale, req));
    xcb_window_t w = window(app, root, 3000, 60, 600, 300);
    geometry(wm, root, 0, 0, 3200, 1080);
    geometry(app, root, 0, 0, 4800, 1620);
    geometry(wm, w, 2000, 40, 400, 200);
    geometry(app, w, 3000, 60, 600, 300);
    resize(app, w, 605, 304);
    geometry(app, w, 3000, 60, 605, 304);
    geometry(wm, w, 2000, 40, 403, 203);
    expect_events(app, w, 605, 304, 1, 0);
    translate(w, root, 11, 7, 3011, 67, w);
    translate(root, w, 3011, 67, 11, 7, XCB_NONE);
    check(app, xcb_warp_pointer_checked(app, XCB_NONE, w, 0, 0, 0, 0, 30, 60));
    query_pointer(app, w, 3030, 120, 30, 60, XCB_NONE);
    query_pointer(wm, root, 2020, 80, 2020, 80, w);
    move(app, w, 150, 60);
    geometry(wm, w, 100, 40, 403, 203);
    geometry(app, w, 150, 60, 605, 304);
    req.num = req.den = 1;
    free(REPLY(app, SetClientScale, req));
    geometry(app, w, 100, 40, 403, 203);

    xcb_window_t frame = window(wm, root, 90, 10, 440, 250);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 10, 30));
    req.num = 2;
    free(REPLY(app, SetClientScale, req));
    geometry(wm, w, 10, 30, 403, 203);
    geometry(app, w, 20, 60, 806, 406);
    req.num = 1;
    free(REPLY(app, SetClientScale, req));
    geometry(app, w, 10, 30, 403, 203);
}

static void
paint(xcb_window_t w, uint32_t color, int x, int y, int width, int height)
{
    xcb_gcontext_t gc = xcb_generate_id(app);
    xcb_rectangle_t rect = { x, y, width, height };
    check(app, xcb_create_gc_checked(app, gc, w, XCB_GC_FOREGROUND, &color));
    check(app, xcb_poly_fill_rectangle_checked(app, w, gc, 1, &rect));
    check(app, xcb_free_gc_checked(app, gc));
}

static void
pixel(xcb_drawable_t drawable, int x, int y, uint32_t expected)
{
    xcb_get_image_reply_t *r = xcb_get_image_reply(wm,
        xcb_get_image(wm, XCB_IMAGE_FORMAT_Z_PIXMAP, drawable, x, y, 1, 1,
                      UINT32_MAX), NULL);
    uint32_t actual;
    assert(r && xcb_get_image_data_length(r) == sizeof(actual));
    memcpy(&actual, xcb_get_image_data(r), sizeof(actual));
    if ((actual & 0xffffff) != expected) {
        fprintf(stderr, "Pixel %d,%d on %x is %#x, expected %#x\n",
                x, y, drawable, actual, expected);
        exit(1);
    }
    free(r);
}

static void
painting(void)
{
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    paint(w, 0xff0000, 0, 0, 800, 400);
    pixel(root, 2399, 249, 0xff0000);
    pixel(root, 2400, 249, 0);
    for (int i = 0; i < 5; i++) {
        uint32_t color = i % 2 ? 0x00ff00 : 0x0000ff;
        paint(w, color, 400, 0, 400, 400);
        pixel(root, 2199, 100, 0xff0000);
        pixel(root, 2200, 100, color);
        pixel(root, 2399, 249, color);
        pixel(root, 2400, 249, 0);
    }
    xcb_window_t frame = window(wm, root, 1980, 20, 440, 250);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 20, 30));
    paint(w, 0x33ff77, 0, 0, 800, 400);
    pixel(root, 2399, 249, 0x33ff77);
    pixel(root, 2400, 249, 0);
    move(wm, frame, 100, 20);
    paint(w, 0xff00ff, 0, 0, 400, 200);
    pixel(root, 519, 249, 0xff00ff);
    pixel(root, 2399, 249, 0);
}

static void
hotplug(void)
{
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    expect_window(w, 2, 1, 400, 200);
    set_output(1, 0, 0, 0);
    expect_window(w, 1, 1, 400, 200);
    set_output(1, 1920, 0, 1);
    expect_window(w, 2, 1, 400, 200);
    for (int i = 0; i < 12; i++) {
        move(wm, w, 1720, 50);
        expect_window(w, 2, 1, 400, 200);
        move(wm, w, 1600, 50);
        expect_window(w, 1, 1, 400, 200);
        move(wm, w, 1720, 50);
        expect_window(w, 1, 1, 400, 200);
        move(wm, w, 2000, 50);
        expect_window(w, 2, 1, 400, 200);
    }
}

static void
expect_error(xcb_connection_t *c, int op, void *data, size_t size, int code)
{
    xcb_generic_error_t *error = NULL;
    unsigned int sequence = request(c, op, data, size);
    void *result = xcb_wait_for_reply(c, sequence, &error);
    assert(!result && error && error->error_code == code);
    free(error);
}

static void
transaction(void)
{
    uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    check(app, xcb_change_window_attributes_checked(app, root, XCB_CW_EVENT_MASK, &mask));
    xXScaleSetCrtcScaleReq req = { .crtc = crtcs[0], .num = 2, .den = 1 };
    expect_error(wm, X_XScaleSetCrtcScale, &req, sizeof(req), XCB_VALUE);
    monitor(0, 0, 0, 1920, 1080);
    monitor(1, 1920, 0, 1920, 1080);
    geometry(app, root, 0, 0, 3840, 2160);
    expect_events(app, root, 3840, 2160, 0, 0);
    scale(0, 2, 1);
    geometry(app, root, 0, 0, 2880, 1080);
    expect_events(app, root, 2880, 1080, 1, 0);

    req.num = 1;
    /* Reject both a failed scale update and a no-op resize. */
    for (int i = 0; i < 2; i++) {
        expect_error(wm, X_XScaleSetCrtcScale, &req, sizeof(req), XCB_VALUE);
        monitor(0, 0, 0, 960, 540);
        monitor(1, 960, 0, 1920, 1080);
        geometry(app, root, 0, 0, 2880, 1080);
        expect_events(app, root, 2880, 1080, 0, 0);
    }
    scale(0, 1, 1);
    geometry(app, root, 0, 0, 3840, 1080);
    expect_events(app, root, 3840, 1080, 1, 0);
}

static void
rollback(void)
{
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    xXScaleSetCrtcScaleReq scale_req = { .crtc = crtcs[0], .num = 1, .den = 2 };
    expect_error(wm, X_XScaleSetCrtcScale, &scale_req, sizeof(scale_req), XCB_VALUE);
    geometry(wm, root, 0, 0, 2880, 1080);
    monitor(0, 0, 0, 1920, 1080);
    monitor(1, 1920, 0, 960, 540);
    xXScaleSetWindowModeReq bad = {
        .window = w, .mode = XSCALE_MODE_CLIENT_VIRT, .fixedNum = 1, .fixedDen = 0
    };
    expect_error(app, X_XScaleSetWindowMode, &bad, sizeof(bad), XCB_VALUE);
    expect_window(w, 2, 1, 400, 200);
    bad.window = root;
    bad.fixedDen = 1;
    expect_error(app, X_XScaleSetWindowMode, &bad, sizeof(bad), XCB_MATCH);
    expect_window(w, 2, 1, 400, 200);

    xcb_window_t wide = window(app, root, 0, 0, 5000, 1);
    xXScaleSetClientScaleReq client = { .num = 8, .den = 1 };
    expect_error(app, X_XScaleSetClientScale, &client, sizeof(client), XCB_ALLOC);
    geometry(app, root, 0, 0, 2880, 1080);
    geometry(app, wide, 0, 0, 5000, 1);
    expect_window(w, 2, 1, 400, 200);
}

static void
capture(int output, xcb_pixmap_t pixmap)
{
    xXScalePresentCrtcPixmapReq req = { .crtc = crtcs[output], .pixmap = pixmap };
    free(REPLY(wm, PresentCrtcPixmap, req));
}

static xcb_pixmap_t
scanout_buffer(void)
{
    xcb_pixmap_t dst = xcb_generate_id(wm);
    check(wm, xcb_create_pixmap_checked(wm, 24, dst, root, 1920, 1080));
    return dst;
}

static void
uhd(void)
{
    /* Change the second mode without any SetCrtcScale requests. */
    xcb_randr_mode_t fhd = mode;
    const char name[] = "3840x2160";
    xcb_randr_mode_info_t info = {
        .width = 3840, .height = 2160, .dot_clock = 594000000,
        .hsync_start = 4016, .hsync_end = 4104, .htotal = 4400,
        .vsync_start = 2168, .vsync_end = 2178, .vtotal = 2250,
        .name_len = sizeof(name) - 1
    };
    xcb_randr_create_mode_reply_t *created = xcb_randr_create_mode_reply(wm,
        xcb_randr_create_mode(wm, root, info, sizeof(name) - 1, name), NULL);
    assert(created);
    mode = created->mode;
    free(created);
    check(wm, xcb_randr_add_output_mode_checked(wm, outputs[1], mode));
    set_output(1, 1920, 0, 1);
    monitor(1, 1920, 0, 1920, 1080);
    geometry(wm, root, 0, 0, 3840, 1080);
    xXScaleGetCrtcScaleReq get = { .crtc = crtcs[1] };
    xXScaleCrtcScaleReply *r = REPLY(wm, GetCrtcScale, get);
    assert(r->num == 2 && r->den == 1 && r->physW == 3840 && r->physH == 2160);
    free(r);
    xcb_window_t w = window(app, root, 40, 30, 640, 480);
    automatic(w);
    expect_window(w, 1, 1, 640, 480);
    move(wm, w, 3200, 600);
    expect_window(w, 2, 1, 640, 480);
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(wm, RegisterCompositor, reg));
    xcb_pixmap_t dst = xcb_generate_id(wm);
    check(wm, xcb_create_pixmap_checked(wm, 24, dst, root, 3840, 2160));
    paint(w, 0x123456, 0, 0, 1280, 960);
    paint(w, 0xffffff, 1279, 959, 1, 1);
    capture(1, dst);
    pixel(dst, 3838, 2159, 0x123456);
    pixel(dst, 3839, 2159, 0xffffff);
    check(wm, xcb_warp_pointer_checked(wm, XCB_NONE, root, 0, 0, 0, 0, 3839, 1079));
    query_pointer(app, w, 3839, 1079, 1278, 958, XCB_NONE);
    set_output(1, 0, 0, 0);
    expect_window(w, 1, 1, 640, 480);
    set_output(1, 1920, 0, 1);
    expect_window(w, 2, 1, 640, 480);
    mode = fhd;
    set_output(1, 1920, 0, 1);
    expect_window(w, 1, 1, 640, 480);
    monitor(0, 0, 0, 1920, 1080);
    monitor(1, 1920, 0, 1920, 1080);
}

static void
fractional(void)
{
    /* On a 1920x1080 mode, round(853 * 2.25) is 1919, while
     * round(393 * 2.75) is 1081. Both edges must still fill the mode. */
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(wm, RegisterCompositor, reg));
    xcb_pixmap_t dst = scanout_buffer();
    const int quarters[] = { 9, 11, 13, 14 };
    for (unsigned i = 0; i < sizeof(quarters) / sizeof(quarters[0]); i++) {
        int n = quarters[i];
        int width = (1920 * 4 + n / 2) / n, height = (1080 * 4 + n / 2) / n;
        scale(1, n, 4);
        xcb_window_t w = window(app, root, 1920, 0, width, height);
        paint(w, 0x223344, 0, 0, width, height);
        capture(1, dst);
        pixel(dst, 1919, 1079, 0x223344);
        automatic(w);
        geometry(app, w, 1920, 0, 1920, 1080);
        geometry(wm, w, 1920, 0, width, height);
        paint(w, 0x445566, 0, 0, 1920, 1080);
        paint(w, 0xff3311, 1919, 1079, 1, 1);
        capture(1, dst);
        pixel(dst, 1918, 1079, 0x445566);
        pixel(dst, 1919, 1078, 0x445566);
        pixel(dst, 1919, 1079, 0xff3311);
        paint(w, 0x00ffaa, 1919, 1079, 1, 1);
        capture(1, dst);
        pixel(dst, 1919, 1079, 0x00ffaa);
        resize(wm, w, 320, 180);
        resize(wm, w, width, height);
        geometry(app, w, 1920, 0, 1920, 1080);
        check(app, xcb_destroy_window_checked(app, w));
    }
}

static void
mixed(void)
{
    scale(1, 2, 1);
    scale(0, 5, 4);
    monitor(0, 0, 0, 1536, 864);
    monitor(1, 1536, 0, 960, 540);
    geometry(wm, root, 0, 0, 2496, 864);
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(wm, RegisterCompositor, reg));
    xcb_pixmap_t left = scanout_buffer(), right = scanout_buffer();

    /* A native one-pixel line must survive both an odd logical origin
     * on the fractional output and a redraw on the integer output. */
    xcb_window_t w = window(app, root, 101, 41, 320, 200);
    automatic(w);
    expect_window(w, 5, 4, 320, 200);
    paint(w, 0x2277bb, 0, 0, 400, 250);
    paint(w, 0xffffff, 25, 0, 1, 250);
    capture(0, left);
    pixel(left, 150, 60, 0x2277bb);
    pixel(left, 151, 60, 0xffffff);
    pixel(left, 152, 60, 0x2277bb);
    move(wm, w, 1600, 40);
    expect_window(w, 2, 1, 320, 200);
    paint(w, 0x114411, 0, 0, 640, 400);
    paint(w, 0xffffff, 25, 0, 1, 400);
    capture(0, left);
    capture(1, right);
    pixel(left, 151, 60, 0);
    pixel(right, 152, 100, 0x114411);
    pixel(right, 153, 100, 0xffffff);
    pixel(right, 154, 100, 0x114411);
    check(app, xcb_destroy_window_checked(app, w));

    /* A fixed-density client keeps its backing on either monitor. */
    xXScaleSetClientScaleReq client = { .num = 2, .den = 1 };
    free(REPLY(app, SetClientScale, client));
    w = window(app, root, 3200, 80, 640, 400);
    geometry(wm, w, 1600, 40, 320, 200);
    paint(w, 0x1177cc, 0, 0, 320, 400);
    paint(w, 0x88ff00, 320, 0, 320, 400);
    capture(1, right);
    pixel(right, 447, 100, 0x1177cc);
    pixel(right, 448, 100, 0x88ff00);
    move(wm, w, 100, 40);
    geometry(app, w, 200, 80, 640, 400);
    geometry(wm, w, 100, 40, 320, 200);
    capture(0, left);
    capture(1, right);
    pixel(right, 448, 100, 0);
    pixel(left, 124, 60, 0);
    pixel(left, 125, 60, 0x1177cc);
    pixel(left, 324, 60, 0x1177cc);
    pixel(left, 325, 60, 0x88ff00);
    pixel(left, 524, 60, 0x88ff00);
    pixel(left, 525, 60, 0);
}

static void
seam(void)
{
    scale(1, 2, 1);
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(wm, RegisterCompositor, reg));
    xcb_pixmap_t left = scanout_buffer(), right = scanout_buffer();
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    move(wm, w, 1720, 50);
    expect_window(w, 2, 1, 400, 200);
    paint(w, 0xff0000, 0, 0, 400, 400);
    paint(w, 0x00ff00, 400, 0, 400, 400);
    paint(w, 0xffffff, 425, 0, 1, 400);
    capture(0, left);
    capture(1, right);
    pixel(left, 1719, 100, 0);
    pixel(left, 1720, 100, 0xff0000);
    pixel(left, 1919, 100, 0xff0000);
    pixel(right, 0, 200, 0x00ff00);
    pixel(right, 24, 200, 0x00ff00);
    pixel(right, 25, 200, 0xffffff);
    pixel(right, 26, 200, 0x00ff00);
    pixel(right, 400, 200, 0);

    move(wm, w, 1600, 50);
    expect_window(w, 1, 1, 400, 200);
    paint(w, 0x0088ee, 0, 0, 400, 200);
    capture(1, right);
    capture(0, left);
    pixel(left, 1919, 100, 0x0088ee);
    pixel(right, 0, 200, 0x0088ee);
    pixel(right, 159, 200, 0x0088ee);
    pixel(right, 160, 200, 0);
    check(app, xcb_unmap_window_checked(app, w));
    capture(0, left);
    capture(1, right);
    pixel(left, 1919, 100, 0);
    pixel(right, 0, 200, 0);

    xcb_window_t bordered = window(app, root, 1980, 100, 100, 100);
    uint32_t border = 0xff3333, width = 2;
    check(app, xcb_change_window_attributes_checked(app, bordered, XCB_CW_BORDER_PIXEL, &border));
    check(app, xcb_configure_window_checked(app, bordered, XCB_CONFIG_WINDOW_BORDER_WIDTH,
                                            &width));
    automatic(bordered);
    paint(bordered, 0x8899ff, 0, 0, 200, 200);
    capture(1, right);
    pixel(right, 119, 210, 0);
    pixel(right, 120, 210, border);
    pixel(right, 123, 210, border);
    pixel(right, 124, 210, 0x8899ff);
    pixel(right, 323, 210, 0x8899ff);
    pixel(right, 324, 210, border);
    pixel(right, 327, 210, border);
    pixel(right, 328, 210, 0);
}

static void
argb(void)
{
    scale(1, 2, 1);
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(wm, RegisterCompositor, reg));
    xcb_pixmap_t dst = scanout_buffer();
    xcb_window_t under = window(app, root, 1960, 20, 220, 180);
    paint(under, 0x0000ff, 0, 0, 220, 180);
    xcb_window_t frame = window(wm, root, 1980, 30, 140, 140);
    paint(frame, 0x338800, 0, 0, 140, 140);
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(app)).data;
    xcb_depth_iterator_t depths = xcb_screen_allowed_depths_iterator(screen);
    while (depths.rem && depths.data->depth != 32)
        xcb_depth_next(&depths);
    assert(depths.rem && depths.data->visuals_len);
    xcb_visualid_t visual = xcb_depth_visuals(depths.data)[0].visual_id;
    xcb_colormap_t cmap = xcb_generate_id(app);
    check(app, xcb_create_colormap_checked(app, XCB_COLORMAP_ALLOC_NONE, cmap, root, visual));
    xcb_window_t w = xcb_generate_id(app);
    uint32_t attrs[] = { 0, cmap };
    check(app, xcb_create_window_checked(app, 32, w, root, 2000, 50, 100, 100,
        0, XCB_WINDOW_CLASS_INPUT_OUTPUT, visual, XCB_CW_BORDER_PIXEL | XCB_CW_COLORMAP, attrs));
    automatic(w);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 20, 20));
    check(app, xcb_map_window_checked(app, w));
    paint(w, 0xff00ff00, 0, 0, 200, 200);
    paint(w, 0xffffffff, 25, 0, 1, 200);
    paint(w, 0x80800000, 60, 0, 20, 200);
    capture(1, dst);
    pixel(dst, 130, 130, 0x338800);
    pixel(dst, 184, 130, 0x00ff00);
    pixel(dst, 185, 130, 0xffffff);
    pixel(dst, 186, 130, 0x00ff00);
    pixel(dst, 225, 130, 0x80007f);
    paint(under, 0x00ff00, 0, 0, 220, 180);
    capture(1, dst);
    pixel(dst, 225, 130, 0x807f00);

    check(app, xcb_unmap_window_checked(app, w));
    check(wm, xcb_reparent_window_checked(wm, w, root, 2000, 50));
    check(wm, xcb_destroy_window_checked(wm, frame));
    check(app, xcb_destroy_window_checked(app, under));
    uint32_t background = 0x0000ff;
    check(wm, xcb_change_window_attributes_checked(wm, root, XCB_CW_BACK_PIXEL, &background));
    check(wm, xcb_clear_area_checked(wm, 0, root, 0, 0, 0, 0));
    pixel(root, 2032, 65, background);
    check(app, xcb_map_window_checked(app, w));
    paint(w, 0x80800000, 0, 0, 200, 200);
    capture(1, dst);
    pixel(dst, 225, 130, 0x80007f);
    /* Reading a logical screenshot must not change later alpha blending. */
    pixel(root, 2032, 65, 0x80007f);
    xcb_gcontext_t gc = xcb_generate_id(wm);
    uint32_t include = XCB_SUBWINDOW_MODE_INCLUDE_INFERIORS;
    check(wm, xcb_create_gc_checked(wm, gc, dst, XCB_GC_SUBWINDOW_MODE, &include));
    check(wm, xcb_copy_area_checked(wm, root, dst, gc, 1995, 60, 10, 10, 50, 10));
    pixel(dst, 14, 15, background);
    pixel(dst, 15, 15, 0x80007f);
    pixel(dst, 47, 15, 0x80007f);
    check(wm, xcb_copy_plane_checked(wm, root, dst, gc, 1995, 60, 10, 10, 50, 10, 0x80));
    pixel(dst, 14, 15, 0);
    pixel(dst, 47, 15, 1);
    check(wm, xcb_free_gc_checked(wm, gc));
#ifdef TEST_RENDER
    xcb_render_query_pict_formats_reply_t *formats =
        xcb_render_query_pict_formats_reply(wm, xcb_render_query_pict_formats(wm), NULL);
    assert(formats);
    xcb_render_pictscreen_t *ps = xcb_render_query_pict_formats_screens_iterator(formats).data;
    xcb_render_pictformat_t format = 0;
    for (xcb_render_pictdepth_iterator_t d = xcb_render_pictscreen_depths_iterator(ps);
         d.rem; xcb_render_pictdepth_next(&d)) {
        for (xcb_render_pictvisual_iterator_t v = xcb_render_pictdepth_visuals_iterator(d.data);
             v.rem; xcb_render_pictvisual_next(&v))
            if (v.data->visual == screen->root_visual)
                format = v.data->format;
    }
    free(formats);
    assert(format);
    xcb_render_picture_t src = xcb_generate_id(wm), target = xcb_generate_id(wm);
    check(wm, xcb_render_create_picture_checked(wm, src, root, format,
                                                XCB_RENDER_CP_SUBWINDOW_MODE, &include));
    check(wm, xcb_render_create_picture_checked(wm, target, dst, format, 0, NULL));
    check(wm, xcb_render_composite_checked(wm, XCB_RENDER_PICT_OP_SRC, src, XCB_NONE,
                                          target, 1995, 60, 0, 0, 10, 10, 50, 10));
    pixel(dst, 14, 15, background);
    pixel(dst, 47, 15, 0x80007f);
    check(wm, xcb_render_free_picture_checked(wm, src));
    check(wm, xcb_render_free_picture_checked(wm, target));
#endif
#ifdef TEST_SHM
    xcb_shm_seg_t seg = xcb_generate_id(wm);
    xcb_shm_create_segment_reply_t *shm = xcb_shm_create_segment_reply(wm,
        xcb_shm_create_segment(wm, seg, 4096, 0), NULL);
    assert(shm && shm->nfd == 1);
    int fd = *xcb_shm_create_segment_reply_fds(wm, shm);
    free(shm);
    xcb_shm_get_image_reply_t *image = xcb_shm_get_image_reply(wm,
        xcb_shm_get_image(wm, root, 2032, 65, 1, 1, UINT32_MAX,
                          XCB_IMAGE_FORMAT_Z_PIXMAP, seg, 0), NULL);
    uint32_t color;
    assert(image && image->size == sizeof(color));
    assert(read(fd, &color, sizeof(color)) == sizeof(color));
    assert((color & 0xffffff) == 0x80007f);
    free(image);
    close(fd);
    check(wm, xcb_shm_detach_checked(wm, seg));
#endif
    paint(w, 0x80008000, 0, 0, 200, 200);
    capture(1, dst);
    pixel(dst, 225, 130, 0x00807f);
}

#ifdef TEST_PRESENT
static void
submit(xcb_window_t win, int serial, uint32_t color, int options, int mode_expected)
{
    xcb_pixmap_t px = xcb_generate_id(app);
    check(app, xcb_create_pixmap_checked(app, 24, px, root, 1920, 1080));
    paint(px, color, 0, 0, 1920, 1080);
    check(app, xcb_present_pixmap_checked(app, win, px, serial,
        XCB_NONE, XCB_NONE, 0, 0, crtcs[1], XCB_NONE, XCB_NONE,
        options, 0, 0, 0, 0, NULL));
    check(app, xcb_free_pixmap_checked(app, px));
    for (;;) {
        xcb_generic_event_t *ev = xcb_wait_for_event(app);
        assert(ev && ev->response_type);
        if (ev->response_type == XCB_GE_GENERIC) {
            xcb_present_complete_notify_event_t *e = (void *) ev;
            assert(e->event_type == XCB_PRESENT_COMPLETE_NOTIFY && e->window == win);
            if (e->serial != serial || e->mode != mode_expected)
                fprintf(stderr, "Present serial %u mode %u, expected %d mode %d\n",
                        e->serial, e->mode, serial, mode_expected);
            assert(e->serial == serial && e->mode == mode_expected);
            free(ev);
            break;
        }
        free(ev);
    }
    pixel(win, 40, 20, color);
}

static void
present(void)
{
    scale(1, 2, 1);
    xcb_present_query_version_reply_t *version = xcb_present_query_version_reply(
        app, xcb_present_query_version(app, 1, 0), NULL);
    assert(version);
    free(version);
    xcb_window_t w = window(app, root, 1920, 0, 960, 540);
    automatic(w);
    expect_window(w, 2, 1, 960, 540);
    check(app, xcb_present_select_input_checked(app, xcb_generate_id(app), w,
                                                XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY));
    submit(w, 1, 0x224466, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);
    submit(w, 2, 0x77aa11, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);
    submit(w, 3, 0x335511, XCB_PRESENT_OPTION_COPY, XCB_PRESENT_COMPLETE_MODE_COPY);
    xcb_window_t above = window(wm, root, 2000, 150, 100, 100);
    submit(w, 4, 0x559922, 0, XCB_PRESENT_COMPLETE_MODE_COPY);
    check(wm, xcb_destroy_window_checked(wm, above));
    submit(w, 5, 0x3377ff, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);
    move(wm, w, 40, 20);
    expect_window(w, 1, 1, 960, 540);
    paint(w, 0x123456, 0, 0, 960, 540);
    pixel(root, 100, 100, 0x123456);
    move(wm, w, 1920, 0);
    submit(w, 6, 0xff7733, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);

    /* A compositor can take over during a direct flip. Disconnect it
     * without unregistering, then verify that direct flips resume. */
    xcb_connection_t *cm = connect_compositor();
    xcb_window_t marker = window(cm, root, 20, 20, 4, 4);
    uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    check(app, xcb_change_window_attributes_checked(app, marker, XCB_CW_EVENT_MASK, &mask));
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(cm, RegisterCompositor, reg));
    submit(w, 7, 0x44cc00, 0, XCB_PRESENT_COMPLETE_MODE_COPY);
    xcb_disconnect(cm);
    for (;;) {
        xcb_generic_event_t *ev = xcb_wait_for_event(app);
        assert(ev && ev->response_type);
        int gone = ev->response_type == XCB_DESTROY_NOTIFY &&
                   ((xcb_destroy_notify_event_t *) ev)->window == marker;
        free(ev);
        if (gone)
            break;
    }
    submit(w, 8, 0x550033, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);
    scale(1, 1, 1);
    expect_window(w, 1, 1, 960, 540);
    scale(1, 2, 1);
    expect_window(w, 2, 1, 960, 540);
    submit(w, 9, 0x113377, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);
    scale(1, 9, 4);
    resize(wm, w, 853, 480);
    geometry(app, w, 1920, 0, 1920, 1080);
    submit(w, 10, 0x349988, 0, XCB_PRESENT_COMPLETE_MODE_FLIP);
    /* Destroy the window while another frame is queued. */
    xcb_pixmap_t frame = xcb_generate_id(app);
    check(app, xcb_create_pixmap_checked(app, 24, frame, root, 1920, 1080));
    xcb_present_pixmap(app, w, frame, 11, XCB_NONE, XCB_NONE, 0, 0,
                       crtcs[1], XCB_NONE, XCB_NONE, 0, 0, 0, 0, 0, NULL);
    xcb_free_pixmap(app, frame);
    check(app, xcb_destroy_window_checked(app, w));
    monitor(1, 1920, 0, 853, 480);
}
#endif

static void
scanout(void)
{
    for (int minor = 0; minor <= 2; minor++) {
        xXScaleQueryVersionReq query = { .majorVersion = 1, .minorVersion = minor };
        xXScaleQueryVersionReply *version = REPLY(wm, QueryVersion, query);
        assert(version->majorVersion == 1 && version->minorVersion == (minor ? 1 : 0));
        free(version);
    }
    /* At 192 DPI the 600 logical pixel minimum caps 1080p at 1.75x. */
    monitor(1, 1920, 0, 1097, 617);
    geometry(wm, root, 0, 0, 3017, 1080);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    expect_window(w, 7, 4, 400, 200);
    scale(1, 2, 1);
    expect_window(w, 2, 1, 400, 200);
    xXScaleRegisterCompositorReq reg = { .window = root, .enable = 1 };
    free(REPLY(wm, RegisterCompositor, reg));
    expect_error(app, X_XScaleRegisterCompositor, &reg, sizeof(reg), XCB_ACCESS);

    xcb_pixmap_t dst = scanout_buffer();
    xXScalePresentCrtcPixmapReq present = { .crtc = crtcs[1], .pixmap = dst };
    expect_error(app, X_XScalePresentCrtcPixmap, &present, sizeof(present), XCB_ACCESS);
#ifdef TEST_FDS
    /* The server must consume the descriptor even on a rejected request. */
    present.flags = XSCALE_PRESENT_FLAG_IN_FENCE;
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    close(pipefd[1]);
    xcb_send_fd(wm, pipefd[0]);
    present.pixmap = root;
    expect_error(wm, X_XScalePresentCrtcPixmap, &present, sizeof(present), XCB_PIXMAP);
    present.pixmap = dst;
    assert(pipe(pipefd) == 0);
    assert(write(pipefd[1], "x", 1) == 1);
    close(pipefd[1]);
    xcb_send_fd(wm, pipefd[0]);
    xXScalePresentCrtcPixmapReply *submitted = REPLY(wm, PresentCrtcPixmap, present);
    assert(!submitted->nfd && !submitted->hasReleaseFence && !submitted->status);
    free(submitted);
    present.flags = XSCALE_PRESENT_FLAG_OUT_FENCE;
    submitted = REPLY(wm, PresentCrtcPixmap, present);
    assert(submitted->nfd == 1 && submitted->hasReleaseFence && !submitted->status);
    int release = *xcb_get_reply_fds(wm, submitted, sizeof(*submitted));
    char tag;
    assert(read(release, &tag, 1) == 1 && tag == 'r');
    close(release);
    free(submitted);
    present.flags = 0;
#endif
    paint(w, 0xff0000, 0, 0, 800, 400);
    capture(1, dst);
    pixel(dst, 159, 100, 0);
    pixel(dst, 160, 100, 0xff0000);
    pixel(dst, 959, 499, 0xff0000);
    pixel(dst, 960, 499, 0);
    for (int i = 0; i < 5; i++) {
        uint32_t color = i % 2 ? 0x00ff00 : 0x0000ff;
        paint(w, color, 25, 0, 1, 400);
        capture(1, dst);
        pixel(dst, 184, 120, 0xff0000);
        pixel(dst, 185, 120, color);
        pixel(dst, 186, 120, 0xff0000);
    }
    xcb_window_t frame = window(wm, root, 1980, 20, 440, 250);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 20, 30));
    paint(w, 0x00aa55, 0, 0, 800, 400);
    paint(w, 0xffffff, 25, 0, 1, 400);
    capture(1, dst);
    pixel(dst, 184, 120, 0x00aa55);
    pixel(dst, 185, 120, 0xffffff);
    pixel(dst, 186, 120, 0x00aa55);
    move(wm, frame, 2020, 100);
    capture(1, dst);
    pixel(dst, 185, 120, 0);
    pixel(dst, 265, 280, 0xffffff);

    /* Fractional origin and odd size must still yield unfiltered pixels. */
    scale(1, 5, 4);
    set_output(1, 0, 0, 0);
    set_output(1, 1920, 0, 1);
    monitor(1, 1920, 0, 1536, 864);
    check(wm, xcb_reparent_window_checked(wm, w, root, 2001, 51));
    resize(wm, w, 401, 201);
    expect_window(w, 5, 4, 401, 201);
    paint(w, 0x5500aa, 0, 0, 501, 251);
    paint(w, 0x00ffff, 250, 0, 1, 251);
    capture(1, dst);
    pixel(dst, 350, 100, 0x5500aa);
    pixel(dst, 351, 100, 0x00ffff);
    pixel(dst, 352, 100, 0x5500aa);
    reg.enable = 0;
    free(REPLY(wm, RegisterCompositor, reg));
    expect_error(wm, X_XScalePresentCrtcPixmap, &present, sizeof(present), XCB_ACCESS);
    scale(1, 1, 1);
    set_output(1, 0, 0, 0);
    set_output(1, 1920, 0, 1);
    monitor(1, 1920, 0, 1920, 1080);
    expect_window(w, 1, 1, 401, 201);
    paint(w, 0xff1122, 0, 0, 401, 201);
    pixel(root, 2100, 100, 0xff1122);
    check(wm, xcb_free_pixmap_checked(wm, dst));
}

#ifdef TEST_XI2
static void
input(void)
{
    xcb_input_xi_query_version_reply_t *version = xcb_input_xi_query_version_reply(
        app, xcb_input_xi_query_version(app, 2, 2), NULL);
    assert(version && version->major_version == 2);
    free(version);
    xcb_input_xi_query_device_reply_t *devices = xcb_input_xi_query_device_reply(
        app, xcb_input_xi_query_device(app, XCB_INPUT_DEVICE_ALL_MASTER), NULL);
    assert(devices);
    int device = 0;
    for (xcb_input_xi_device_info_iterator_t it = xcb_input_xi_query_device_infos_iterator(devices);
         it.rem; xcb_input_xi_device_info_next(&it)) {
        if (it.data->type == XCB_INPUT_DEVICE_TYPE_MASTER_POINTER)
            device = it.data->deviceid;
    }
    free(devices);
    assert(device);
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    xcb_window_t sub = window(app, w, 300, 90, 100, 60);
    check(app, xcb_warp_pointer_checked(app, XCB_NONE, sub, 0, 0, 0, 0, 10, 20));
    query_pointer(app, sub, 2155, 105, 10, 20, XCB_NONE);
    query_pointer(app, w, 2155, 105, 310, 110, sub);
    translate(w, sub, 305, 93, 5, 3, XCB_NONE);
    translate(sub, w, 5, 3, 305, 93, sub);
    translate(root, w, 2155, 105, 310, 110, sub);
    translate(w, root, 799, 399, 2400, 250, w);
    translate(w, root, -1, -1, 2000, 50, XCB_NONE);
    xcb_window_t frame = window(wm, root, 1980, 20, 440, 250);
    check(wm, xcb_reparent_window_checked(wm, w, frame, 20, 30));
    scale(1, 3, 2);
    check(app, xcb_input_xi_warp_pointer_checked(app, XCB_NONE, sub, 0, 0, 0, 0,
                                               6 << 16, 6 << 16, device));
    query_pointer(app, sub, 2204, 114, 6, 6, XCB_NONE);
    check(app, xcb_warp_pointer_checked(app, XCB_NONE, root, 0, 0, 0, 0, 2203, 113));
    xcb_input_xi_query_pointer_reply_t *point = xcb_input_xi_query_pointer_reply(
        app, xcb_input_xi_query_pointer(app, sub, device), NULL);
    assert(point && point->same_screen);
    assert(point->win_x == (9 << 15) && point->win_y == (9 << 15));
    free(point);
    translate(w, sub, 305, 93, 5, 3, XCB_NONE);
    /* An odd logical coordinate falls between backing pixels at 1.5x.
     * QueryPointer and TranslateCoordinates must pick the same child. */
    xcb_window_t edge = window(app, w, 152, 12, 25, 30);
    check(app, xcb_warp_pointer_checked(app, XCB_NONE, root, 0, 0, 0, 0, 2101, 60));
    query_pointer(app, w, 2101, 60, 152, 15, edge);
    translate(root, w, 2101, 60, 152, 15, edge);
    xcb_rectangle_t shape = { 0, 0, 150, 300 };
    check(app, xcb_shape_rectangles_checked(app, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT,
                                           XCB_CLIP_ORDERING_UNSORTED, w, 0, 0, 1, &shape));
    translate(root, frame, 2099, 100, 119, 80, w);
    translate(root, frame, 2100, 100, 120, 80, XCB_NONE);
    shape.width = 152;
    check(app, xcb_shape_rectangles_checked(app, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_INPUT,
                                           XCB_CLIP_ORDERING_UNSORTED, w, 0, 0, 1, &shape));
    query_pointer(app, frame, 2101, 60, 121, 40, XCB_NONE);
    translate(root, frame, 2101, 60, 121, 40, XCB_NONE);

    xcb_rectangle_t bounds[] = { { 0, 0, 60, 150 }, { 90, 0, 60, 150 } };
    check(app, xcb_shape_rectangles_checked(app, XCB_SHAPE_SO_SET, XCB_SHAPE_SK_BOUNDING,
                                           XCB_CLIP_ORDERING_UNSORTED, w, 0, 0, 2, bounds));
    grab(w, w);
    check(app, xcb_warp_pointer_checked(app, XCB_NONE, root, 0, 0, 0, 0, 2050, 60));
    query_pointer(app, w, 2060, 60, 90, 15, XCB_NONE);
    check(app, xcb_ungrab_pointer_checked(app, XCB_CURRENT_TIME));
}
#endif

#ifdef TEST_COMPOSITE
static void
legacy_compositor(void)
{
    xcb_connection_t *cm = connect_compositor();
    xcb_composite_query_version_reply_t *ver = xcb_composite_query_version_reply(
        cm, xcb_composite_query_version(cm, 0, 4), NULL);
    assert(ver);
    free(ver);
    scale(1, 2, 1);
    xcb_window_t first = window(app, root, 1960, 80, 280, 140);
    xcb_window_t second = window(app, root, 2320, 80, 280, 140);
    automatic(first);
    automatic(second);
    check(cm, xcb_composite_redirect_window_checked(cm, first, XCB_COMPOSITE_REDIRECT_MANUAL));
    expect_window(first, 1, 1, 280, 140);
    expect_window(second, 2, 1, 280, 140);
    check(cm, xcb_composite_unredirect_window_checked(cm, first, XCB_COMPOSITE_REDIRECT_MANUAL));
    expect_window(first, 2, 1, 280, 140);
    check(cm, xcb_composite_redirect_subwindows_checked(cm, root, XCB_COMPOSITE_REDIRECT_MANUAL));
    expect_window(first, 1, 1, 280, 140);
    expect_window(second, 1, 1, 280, 140);
    xcb_window_t third = window(app, root, 2000, 250, 200, 100);
    automatic(third);
    expect_window(third, 1, 1, 200, 100);
    check(app, xcb_destroy_window_checked(app, second));
    scale(1, 3, 2);
    expect_window(first, 1, 1, 280, 140);
    /* Synchronize on the scale event caused by the compositor disconnect. */
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_event(app)))
        free(ev);
    xcb_disconnect(cm);
    do {
        ev = xcb_wait_for_event(app);
        assert(ev && ev->response_type);
        int restored = ev->response_type == notify;
        free(ev);
        if (restored)
            break;
    } while (1);
    expect_window(first, 3, 2, 280, 140);
    expect_window(third, 3, 2, 200, 100);
    paint(third, 0x224466, 0, 0, 300, 150);
    pixel(root, 2199, 349, 0x224466);
}

static void
composite(void)
{
    xcb_composite_query_version_reply_t *ver = xcb_composite_query_version_reply(
        wm, xcb_composite_query_version(wm, 0, 4), NULL);
    assert(ver);
    free(ver);
    scale(1, 2, 1);
    xcb_window_t w = window(app, root, 2000, 50, 400, 200);
    automatic(w);
    xcb_pixmap_t pixmap = xcb_generate_id(wm);
    check(wm, xcb_composite_name_window_pixmap_checked(wm, w, pixmap));
    geometry(wm, pixmap, 0, 0, 800, 400);
    paint(w, 0xff3300, 0, 0, 800, 400);
    pixel(pixmap, 799, 399, 0xff3300);
    scale(1, 5, 4);
    expect_window(w, 5, 4, 400, 200);
    check(wm, xcb_free_pixmap_checked(wm, pixmap));
    pixmap = xcb_generate_id(wm);
    check(wm, xcb_composite_name_window_pixmap_checked(wm, w, pixmap));
    geometry(wm, pixmap, 0, 0, 500, 250);
    check(wm, xcb_free_pixmap_checked(wm, pixmap));
}
#endif

int
main(int argc, char **argv)
{
    assert(argc == 2 || argc == 5);
    int disabled = !strcmp(argv[1], "disabled") || !strcmp(argv[1], "no-composite");
    setup(argc == 5 ? argv + 2 : NULL, !disabled);
    if (disabled) {
        monitor(1, 1920, 0, 1920, 1080);
        xcb_window_t w = window(app, root, 2000, 50, 400, 200);
        geometry(wm, w, 2000, 50, 400, 200);
        paint(w, 0x1177ff, 0, 0, 400, 200);
        pixel(root, 2100, 100, 0x1177ff);
    } else if (!strcmp(argv[1], "layout"))
        layout();
    else if (!strcmp(argv[1], "grid"))
        grid();
    else if (!strcmp(argv[1], "configure"))
        configure();
    else if (!strcmp(argv[1], "reparent"))
        reparent();
    else if (!strcmp(argv[1], "virtual"))
        virtual_client();
    else if (!strcmp(argv[1], "grab"))
        grab_test();
    else if (!strcmp(argv[1], "wm"))
        window_manager();
    else if (!strcmp(argv[1], "paint"))
        painting();
    else if (!strcmp(argv[1], "hotplug"))
        hotplug();
    else if (!strcmp(argv[1], "rollback"))
        rollback();
    else if (!strcmp(argv[1], "transaction"))
        transaction();
    else if (!strcmp(argv[1], "scanout"))
        scanout();
    else if (!strcmp(argv[1], "seam"))
        seam();
    else if (!strcmp(argv[1], "mixed"))
        mixed();
    else if (!strcmp(argv[1], "fractional"))
        fractional();
    else if (!strcmp(argv[1], "uhd"))
        uhd();
    else if (!strcmp(argv[1], "argb"))
        argb();
#ifdef TEST_PRESENT
    else if (!strcmp(argv[1], "present"))
        present();
#endif
#ifdef TEST_XI2
    else if (!strcmp(argv[1], "input"))
        input();
#endif
#ifdef TEST_COMPOSITE
    else if (!strcmp(argv[1], "composite"))
        composite();
    else if (!strcmp(argv[1], "legacy"))
        legacy_compositor();
#endif
    else
        return 1;
    xcb_disconnect(wm);
    xcb_disconnect(app);
    return 0;
}
