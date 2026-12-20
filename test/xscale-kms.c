/* SPDX-License-Identifier: MIT OR X11
 *
 * Exercise the modesetting submission/retirement code with synchronous
 * failures and deferred DRM callbacks, without taking control of a device.
 */
#include <dix-config.h>
#undef NDEBUG
#include <assert.h>
#include <unistd.h>

#include "hw/xfree86/drivers/video/modesetting/driver.h"
#include "hw/xfree86/drivers/video/modesetting/drmmode_bo.h"

RegDataRec RegionEmptyData;
static ScreenRec screen;
static modesettingRec ms;
static ScrnInfoRec scrn = { .driverPrivate = &ms };
static drmmode_crtc_private_rec priv;
static xf86CrtcRec crtc = {
    .scrn = &scrn, .driver_private = &priv, .rotation = RR_Rotate_0,
    .mode = { .HDisplay = 1920, .VDisplay = 1080 },
    .bounds = { 1920, 0, 2880, 540 },
};
static RRCrtcRec rr = { .pScreen = &screen, .devPrivate = &crtc };
static PixmapRec pixmap = {
    .drawable = { .pScreen = &screen, .width = 1920, .height = 1080 },
};
static ms_drm_handler_proc notify;
static ms_drm_abort_proc cancel;
static void *closure;
static uint32_t issued, removed, sequence, last_fb, last_flags;
static int completed, aborted, copies;
static Bool fail_alloc, fail_flip, fail_copy;
static int release_fd = -1;

Bool
ms_tearfree_is_active_on_crtc(xf86CrtcPtr c)
{
    return c == &crtc;
}

int
ms_flush_drm_events(ScreenPtr s)
{
    return 0;
}

int
ms_get_crtc_ust_msc(xf86CrtcPtr c, CARD64 *ust, CARD64 *msc)
{
    *ust = 100;
    *msc = 10;
    return Success;
}

static struct gbm_bo *
get_bo(ScreenPtr s, PixmapPtr pix)
{
    assert(s == &screen && pix == &pixmap);
    return (struct gbm_bo *) pix;
}

void
gbm_bo_destroy(struct gbm_bo *bo)
{
    assert(bo == (struct gbm_bo *) &pixmap);
}

int
drmmode_bo_import(drmmode_ptr mode, struct gbm_bo *bo, uint32_t *id)
{
    *id = ++issued;
    return 0;
}

int
drmModeRmFB(int fd, uint32_t fb)
{
    assert(fb && fb <= issued && fb < 32 && !(removed & (1U << fb)));
    removed |= 1U << fb;
    return 0;
}

uint32_t
ms_drm_queue_alloc(xf86CrtcPtr c, void *data, ms_drm_handler_proc handler,
                   ms_drm_abort_proc abort_proc)
{
    assert(!priv.xscale_flip_seq);
    if (fail_alloc)
        return 0;
    notify = handler;
    cancel = abort_proc;
    closure = data;
    return ++sequence;
}

void
ms_drm_abort_seq(ScrnInfoPtr s, uint32_t seq)
{
    assert(s == &scrn && seq == sequence && seq == priv.xscale_flip_seq);
    cancel(closure);
}

int
drmmode_crtc_flip(xf86CrtcPtr c, uint32_t fb, int x, int y, uint32_t flags,
                  void *data, int *out_fence_fd)
{
    assert(c == &crtc && !x && !y && (uintptr_t) data == sequence);
    if (out_fence_fd) {
        assert(*out_fence_fd == -1);
        *out_fence_fd = release_fd;
    } else
        assert(release_fd == -1);
    last_fb = fb;
    last_flags = flags;
    return fail_flip ? -1 : 0;
}

void
drmmode_copy_damage(xf86CrtcPtr c, PixmapPtr dst, RegionPtr damage, Bool empty)
{
    assert(c == &crtc && dst == &pixmap && empty);
    assert(damage->extents.x1 == 1920 && damage->extents.x2 == 2880);
    assert(damage->extents.y1 == 0 && damage->extents.y2 == 540);
    if (!fail_copy)
        RegionEmpty(damage);
    copies++;
}

static void
done(modesettingPtr m, uint64_t msc, uint64_t usec, void *event)
{
    assert(m == &ms && msc == 10 && usec == 100 && event == &rr);
    assert(!priv.xscale_flip_seq && !priv.xscale_pending_fb_id);
    completed++;
}

static void
abandon(modesettingPtr m, void *event)
{
    assert(m == &ms && event == &rr && !priv.xscale_flip_seq);
    aborted++;
}

static Bool
submit(void)
{
    return ms_xscale_flip_crtc(&screen, &crtc, &pixmap, &rr, done, abandon, TRUE);
}

int
main(void)
{
    ms.drmmode.glamor = TRUE;
    ms.drmmode.can_async_flip = TRUE;
    ms.glamor.gbm_bo_from_pixmap = get_bo;
    priv.tearfree.buf[1].fb_id = 100;
    priv.tearfree.buf[1].px = &pixmap;

    priv.tearfree.flip_seq = 1;
    assert(!submit() && !issued);
    priv.tearfree.flip_seq = 0;
    assert(submit() && issued == 1 && !priv.xscale_fb_id);
    assert(last_fb == 1 && (last_flags & DRM_MODE_PAGE_FLIP_ASYNC));
    assert(!submit() && issued == 1 && priv.xscale_pending_fb_id == 1);
    notify(10, 100, closure);
    assert(completed == 1 && priv.xscale_fb_id == 1 && !removed);

    /* Failed submissions leave the event and active scanout with the caller. */
    fail_alloc = TRUE;
    assert(!submit() && !priv.xscale_flip_seq && !aborted);
    fail_alloc = FALSE;
    fail_flip = TRUE;
    assert(!submit() && !priv.xscale_flip_seq && !aborted);
    fail_flip = FALSE;
    assert(submit());
    ms_drm_abort_seq(&scrn, sequence);
    assert(aborted == 1 && priv.xscale_fb_id == 1 && removed == 0x1c);

    /* External submission observes both the acquire fence and target MSC. */
    int fds[2], release = 42;
    assert(pipe(fds) == 0);
    assert(!ms_xscale_present_crtc(&screen, &rr, &pixmap, NULL, fds[0], 0, &release));
    assert(write(fds[1], "x", 1) == 1);
    assert(!ms_xscale_present_crtc(&screen, &rr, &pixmap, NULL, fds[0], 12, &release));
    assert(ms_xscale_present_crtc(&screen, &rr, &pixmap, NULL, fds[0], 11, &release));
    assert(release == -1 && priv.xscale_fb_id == 1 && last_fb == 5);
    notify(10, 100, closure);
    assert(removed == 0x1e && priv.xscale_fb_id == 5 && completed == 1);

    release_fd = fds[0];
    assert(ms_xscale_present_crtc(&screen, &rr, &pixmap, NULL, -1, 0, &release));
    assert(release == fds[0] && priv.xscale_fb_id == 5 && last_fb == 6);
    release_fd = -1;
    close(release);
    close(fds[1]);
    notify(10, 100, closure);
    assert(removed == 0x3e && priv.xscale_fb_id == 6);

    fail_copy = TRUE;
    assert(!ms_xscale_unflip_crtc(&screen, &crtc, &rr, done, abandon));
    fail_copy = FALSE;
    fail_flip = TRUE;
    assert(!ms_xscale_unflip_crtc(&screen, &crtc, &rr, done, abandon));
    fail_flip = FALSE;
    assert(ms_xscale_unflip_crtc(&screen, &crtc, &rr, done, abandon));
    assert(last_fb == 100 && copies == 3 && priv.xscale_fb_id == 6);
    notify(10, 100, closure);
    assert(!priv.xscale_fb_id && completed == 2 && aborted == 1 && removed == 0x7e);
    return 0;
}
