/* SPDX-License-Identifier: MIT OR X11
 *
 * XScale submissions always affect just one scanout. The active framebuffer
 * stays owned by the CRTC until the kernel confirms its replacement.
 */
#include "dix-config.h"
#include "os/xserver_poll.h"
#include "driver.h"
#include "drmmode_bo.h"

struct ms_xscale_flip {
    xf86CrtcPtr crtc;
    void *event;
    ms_pageflip_handler_proc complete;
    ms_pageflip_abort_proc abort;
};

static void
xscale_complete(uint64_t msc, uint64_t usec, void *data)
{
    struct ms_xscale_flip *flip = data;
    modesettingPtr ms = modesettingPTR(flip->crtc->scrn);
    drmmode_crtc_private_ptr priv = flip->crtc->driver_private;

    if (priv->xscale_fb_id)
        drmModeRmFB(ms->fd, priv->xscale_fb_id);
    priv->xscale_fb_id = priv->xscale_pending_fb_id;
    priv->xscale_pending_fb_id = 0;
    priv->xscale_flip_seq = 0;
    if (flip->complete)
        flip->complete(ms, msc, usec, flip->event);
    free(flip);
}

static void
xscale_abort(void *data)
{
    struct ms_xscale_flip *flip = data;
    modesettingPtr ms = modesettingPTR(flip->crtc->scrn);
    drmmode_crtc_private_ptr priv = flip->crtc->driver_private;

    if (priv->xscale_pending_fb_id)
        drmModeRmFB(ms->fd, priv->xscale_pending_fb_id);
    priv->xscale_pending_fb_id = 0;
    priv->xscale_flip_seq = 0;
    if (flip->abort)
        flip->abort(ms, flip->event);
    free(flip);
}

/* NULL pixmap restores the TearFree front buffer, which remains owned by
 * TearFree and must never be released as an imported framebuffer. */
static Bool
queue_scanout(ScreenPtr screen, xf86CrtcPtr crtc, PixmapPtr pixmap,
              void *event, ms_pageflip_handler_proc complete,
              ms_pageflip_abort_proc abort, Bool async, int *out_fence_fd)
{
    if (!crtc || !ms_tearfree_is_active_on_crtc(crtc))
        return FALSE;

    modesettingPtr ms = modesettingPTR(crtc->scrn);
    drmmode_crtc_private_ptr priv = crtc->driver_private;
    drmmode_tearfree_ptr trf = &priv->tearfree;
    uint32_t fb = 0, flags = DRM_MODE_PAGE_FLIP_EVENT;

    /* A busy output must not stall the event loop waiting for another CRTC
     * or a future VBlank. Give already completed flips a chance to retire. */
    if (priv->xscale_flip_seq || trf->flip_seq) {
        ms_flush_drm_events(screen);
        if (priv->xscale_flip_seq || trf->flip_seq)
            return FALSE;
    }

    if (pixmap) {
        if (!ms->drmmode.glamor || !ms->glamor.gbm_bo_from_pixmap ||
            crtc->transformPresent || crtc->rotation != RR_Rotate_0 ||
            pixmap->drawable.pScreen != screen ||
            pixmap->drawable.width != crtc->mode.HDisplay ||
            pixmap->drawable.height != crtc->mode.VDisplay)
            return FALSE;

        struct gbm_bo *bo = ms->glamor.gbm_bo_from_pixmap(screen, pixmap);
        if (!bo)
            return FALSE;
        int result = drmmode_bo_import(&ms->drmmode, bo, &fb);
        gbm_bo_destroy(bo);
        if (result)
            return FALSE;
        if (async && ms->drmmode.can_async_flip)
            flags |= DRM_MODE_PAGE_FLIP_ASYNC;
    } else {
        unsigned front = trf->back_idx ^ 1;
        RegionPtr damage = &trf->buf[front].dmg;

        fb = trf->buf[front].fb_id;
        if (!fb || !trf->buf[front].px)
            return FALSE;
        RegionReset(damage, &crtc->bounds);
        drmmode_copy_damage(crtc, trf->buf[front].px, damage, TRUE);
        if (RegionNotEmpty(damage))
            return FALSE;
    }

    struct ms_xscale_flip *flip = calloc(1, sizeof(*flip));
    uint32_t seq = flip ? ms_drm_queue_alloc(crtc, flip, xscale_complete, xscale_abort) : 0;
    if (!seq) {
        if (pixmap)
            drmModeRmFB(ms->fd, fb);
        free(flip);
        return FALSE;
    }
    flip->crtc = crtc;
    flip->event = event;
    flip->complete = complete;
    priv->xscale_pending_fb_id = pixmap ? fb : 0;
    priv->xscale_flip_seq = seq;
    if (drmmode_crtc_flip(crtc, fb, 0, 0, flags, (void *) (uintptr_t) seq,
                         out_fence_fd)) {
        ms_drm_abort_seq(crtc->scrn, seq);
        return FALSE;
    }
    /* On submission failure the caller still owns its event. */
    flip->abort = abort;
    return TRUE;
}

Bool
ms_xscale_present_crtc(ScreenPtr screen, RRCrtcPtr rr, PixmapPtr pixmap,
                       RegionPtr damage, int in_fence_fd, CARD64 target_msc,
                       int *out_fence_fd)
{
    if (out_fence_fd)
        *out_fence_fd = -1;
    if (!rr || rr->pScreen != screen || !rr->devPrivate || !pixmap)
        return FALSE;
    /* The common legacy/atomic path can submit for the next VBlank only.
     * Never show a frame earlier than requested or block the X server. */
    if (target_msc) {
        CARD64 ust, msc;
        if (ms_get_crtc_ust_msc(rr->devPrivate, &ust, &msc) != Success ||
            (target_msc > msc && target_msc - msc > 1))
            return FALSE;
    }
    if (in_fence_fd >= 0) {
        struct pollfd fd = { .fd = in_fence_fd, .events = POLLIN };
        if (xserver_poll(&fd, 1, 0) <= 0 || !(fd.revents & POLLIN) ||
            (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
            return FALSE;
    }
    return queue_scanout(screen, rr->devPrivate, pixmap, NULL, NULL, NULL,
                         FALSE, out_fence_fd);
}

Bool
ms_xscale_flip_crtc(ScreenPtr screen, xf86CrtcPtr crtc, PixmapPtr pixmap,
                    void *event, ms_pageflip_handler_proc complete,
                    ms_pageflip_abort_proc abort, Bool async)
{
    return pixmap && queue_scanout(screen, crtc, pixmap, event, complete, abort, async,
                                   NULL);
}

Bool
ms_xscale_unflip_crtc(ScreenPtr screen, xf86CrtcPtr crtc,
                      void *event, ms_pageflip_handler_proc complete,
                      ms_pageflip_abort_proc abort)
{
    return queue_scanout(screen, crtc, NULL, event, complete, abort, FALSE, NULL);
}
