/* SPDX-License-Identifier: MIT OR X11
 *
 * Change logical desktop geometry without changing the physical modes.
 */
#include <dix-config.h>

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>

#include "include/scrnintstr.h"
#include "include/windowstr.h"
#include "Xext/randr/randrstr_priv.h"
#include "xscale.h"

/* Parse the complete option, without truncating integers to the wire type
 * or depending on the decimal separator of the server's locale. */
Bool
XScaleParseScale(const char *value, CARD16 *num, CARD16 *den)
{
    unsigned long n, d = 1;
    char *end;

    if (!value)
        return FALSE;
    while (isspace((unsigned char) *value))
        value++;
    if (!isdigit((unsigned char) *value) && *value != '.')
        return FALSE;
    n = strtoul(value, &end, 10);
    if (n > UINT16_MAX)
        return FALSE;
    if (*end == '/') {
        if (!isdigit((unsigned char) *++end))
            return FALSE;
        d = strtoul(end, &end, 10);
        if (d > UINT16_MAX)
            return FALSE;
    } else if (*end == '.') {
        if (!isdigit((unsigned char) *++end))
            return FALSE;
        while (isdigit((unsigned char) *end)) {
            if (d > UINT16_MAX / 10)
                return FALSE;
            n = n * 10 + (*end++ - '0');
            d *= 10;
        }
        while (n % 10 == 0 && d > 1) {
            n /= 10;
            d /= 10;
        }
        if (n > UINT16_MAX)
            return FALSE;
    }
    while (isspace((unsigned char) *end))
        end++;
    CARD16 a = n, b = d;
    if (*end || !XScaleNormalize(&a, &b))
        return FALSE;
    *num = a;
    *den = b;
    return TRUE;
}

/* Only use plausible, approximately square pixels. A bogus physical size
 * in EDID should never turn a usable desktop into a tiny one. */
void
XScaleChooseScale(int width, int height, int mm_width, int mm_height,
                  CARD16 *num, CARD16 *den)
{
    *num = *den = 1;
    if (width <= 0 || height <= 0 || mm_width < 40 || mm_height < 40)
        return;

    double dx = 25.4 * width / mm_width;
    double dy = 25.4 * height / mm_height;
    if (max(dx, dy) > 1.15 * min(dx, dy) || max(dx, dy) > 600)
        return;

    /* Round to quarters at 96 logical DPI, keeping at least 800x600
     * (600x800 in portrait orientation). */
    int quarters = min(16, (int) ((dx + dy) / 48 + 0.5));
    while (quarters > 4 && (XScaleUnscaleDim(max(width, height), quarters, 4) < 800 ||
                            XScaleUnscaleDim(min(width, height), quarters, 4) < 600))
        quarters--;
    if (quarters > 4) {
        *num = quarters;
        *den = 4;
        XScaleNormalize(num, den);
    }
}

typedef struct {
    RRCrtcPtr crtc;
    Bool changed;
    int pos[2], size[2];
    int next_pos[2], next_size[2];
} ScaleOutput;

/*
 * Outputs starting at the same edge form a row or column. Move the entire
 * group together so that resizing the upper left panel in a grid cannot
 * make its right and bottom neighbours overlap. Preserve gaps if possible.
 */
static void
place_axis(ScaleOutput *outputs, int count, int axis)
{
    int cross = 1 - axis;
    int last = INT_MIN;

    for (;;) {
        int pos = INT_MAX, anchor = INT_MIN, limit = INT_MIN;

        for (int i = 0; i < count; i++) {
            int start = outputs[i].pos[axis];
            if (start > last)
                pos = min(pos, start);
        }
        if (pos == INT_MAX)
            return;
        for (int i = 0; i < count; i++) {
            const ScaleOutput *cur = &outputs[i];
            if (cur->pos[axis] != pos)
                continue;
            for (int j = 0; j < count; j++) {
                const ScaleOutput *prev = &outputs[j];
                int end = prev->pos[axis] + prev->size[axis];
                if (end > pos || prev->pos[axis] >= pos)
                    continue;
                Bool overlap = prev->pos[cross] + prev->size[cross] > cur->pos[cross] &&
                               cur->pos[cross] + cur->size[cross] > prev->pos[cross];
                int next_end = prev->next_pos[axis] + prev->next_size[axis];
                if (end == pos && overlap)
                    anchor = max(anchor, next_end);
                /* The horizontal pass can also bring two formerly diagonal
                 * outputs into the same column. Separate them vertically. */
                if (overlap || (axis == 1 &&
                    prev->next_pos[0] + prev->next_size[0] > cur->next_pos[0] &&
                    cur->next_pos[0] + cur->next_size[0] > prev->next_pos[0]))
                    limit = max(limit, next_end);
            }
        }
        int next = max(limit, anchor == INT_MIN ? pos : anchor);
        for (int i = 0; i < count; i++)
            if (outputs[i].pos[axis] == pos)
                outputs[i].next_pos[axis] = next;
        last = pos;
    }
}

static Bool
set_position(rrScrPrivPtr rr, RRCrtcPtr c, int x, int y)
{
    if (c->x == x && c->y == y)
        return TRUE;
    if (!rr->rrCrtcSet || RRCrtcIsLeased(c))
        return FALSE;

    /* Use the driver's normal mode-setting path so GetInfo and VT restore
     * cannot put the output back at its old position. Defer RandR events
     * until every output and the root agree. */
    return rr->rrCrtcSet(c->pScreen, c, c->mode, x, y, c->rotation,
                         c->numOutputs, c->outputs);
}

static Bool
resize_screen(ScreenPtr screen, int w, int h, int mmw, int mmh)
{
    if (screen->width == w && screen->height == h)
        return TRUE;
    /* RandR 1.0 drivers can acknowledge a separate resize as a no-op. */
    return RRScreenSizeSet(screen, w, h, mmw, mmh) &&
           screen->width == w && screen->height == h;
}

static Bool
apply_scale(ScaleScreenPtr ss, RRCrtcPtr crtc, CARD16 num, CARD16 den)
{
    crtc->scale_num = num;
    crtc->scale_den = den;
    RRCrtcGetScanoutSize(crtc, &crtc->logical_w, &crtc->logical_h);
    return !ss->sync_crtc || ss->sync_crtc(crtc->pScreen, crtc);
}

/* A CRTC can acquire a different output or mode after startup. Refresh its
 * policy once the driver has accepted that mode and before sending events. */
void
XScaleRefreshCrtcScale(RRCrtcPtr crtc)
{
    ScaleScreenPtr ss = XScaleGetScreenPriv(crtc->pScreen);
    CARD16 num = 1, den = 1;

    if (!ss || ss->layout_changing || !ss->choose_crtc_scale ||
        !crtc->mode || !crtc->numOutputs || crtc->scale_explicit)
        return;

    ss->choose_crtc_scale(crtc, &num, &den);
    if ((num != crtc->scale_num || den != crtc->scale_den) &&
        !XScaleSetCrtcScale(crtc, num, den))
        ErrorF("XScale cannot apply %u/%u to CRTC %lu, keeping %u/%u\n",
               num, den, (unsigned long) crtc->id, crtc->scale_num, crtc->scale_den);
}

Bool
XScaleSetCrtcScale(RRCrtcPtr crtc, CARD16 num, CARD16 den)
{
    if (!crtc || !crtc->pScreen || !XScaleNormalize(&num, &den) ||
        RRCrtcIsLeased(crtc))
        return FALSE;

    ScreenPtr screen = crtc->pScreen;
    ScaleScreenPtr ss = XScaleGetScreenPriv(screen);
    rrScrPrivPtr rr = rrGetScrPriv(screen);
    CARD16 old_num = crtc->scale_num, old_den = crtc->scale_den;
    int old_w = screen->width, old_h = screen->height;
    int old_mmw = screen->mmWidth, old_mmh = screen->mmHeight;
    int count = 0, width = 0, height = 0;
    Bool ok = FALSE, restored = TRUE;

    if (!ss || !rr || ss->layout_changing)
        return FALSE;
    if (num == old_num && den == old_den)
        return TRUE;
    if (!crtc->mode) {
        if (apply_scale(ss, crtc, num, den))
            return TRUE;
        apply_scale(ss, crtc, old_num, old_den);
        return FALSE;
    }

    int output_count = rr->numOutputs;
    ScaleOutput *outputs = calloc(rr->numCrtcs, sizeof(*outputs));
    Bool *changed = calloc(output_count, sizeof(*changed));
    if (!outputs || (output_count && !changed)) {
        free(outputs);
        free(changed);
        return FALSE;
    }
    Bool screen_changed = rr->changed, layout_changed = rr->layoutChanged;
    Bool config_changed = rr->configChanged;
    for (int i = 0; i < output_count; i++)
        changed[i] = rr->outputs[i]->changed;

    for (int i = 0; i < rr->numCrtcs; i++) {
        RRCrtcPtr c = rr->crtcs[i];
        if (!c->mode)
            continue;
        ScaleOutput *o = &outputs[count++];
        o->crtc = c;
        o->changed = c->changed;
        o->pos[0] = c->x;
        o->pos[1] = c->y;
        RRCrtcGetScanoutSize(c, &o->size[0], &o->size[1]);
        if (c == crtc) {
            int w, h;
            RRCrtcGetPhysicalScanoutSize(c, &w, &h);
            o->next_size[0] = XScaleUnscaleDim(w, num, den);
            o->next_size[1] = XScaleUnscaleDim(h, num, den);
        } else {
            o->next_size[0] = o->size[0];
            o->next_size[1] = o->size[1];
        }
    }

    place_axis(outputs, count, 0);
    place_axis(outputs, count, 1);
    for (int i = 0; i < count; i++) {
        ScaleOutput *o = &outputs[i];
        width = max(width, o->next_pos[0] + o->next_size[0]);
        height = max(height, o->next_pos[1] + o->next_size[1]);
    }
    width = max(width, rr->minWidth);
    height = max(height, rr->minHeight);
    /* Clamping the desktop would leave part of a monitor unreachable. */
    if (width > INT16_MAX || height > INT16_MAX ||
        (rr->maxWidth && width > rr->maxWidth) ||
        (rr->maxHeight && height > rr->maxHeight))
        goto out;

    int mmw = max(1, (width * 254 + 480) / 960);
    int mmh = max(1, (height * 254 + 480) / 960);
    ss->layout_changing = TRUE;
    /* Grow before placing outputs, shrink once all of them fit. */
    if ((width > old_w || height > old_h) &&
        !resize_screen(screen, max(width, old_w), max(height, old_h), mmw, mmh))
        goto rollback;

    if (!apply_scale(ss, crtc, num, den))
        goto rollback;
    for (int i = 0; i < count; i++) {
        ScaleOutput *o = &outputs[i];
        if (!set_position(rr, o->crtc, o->next_pos[0], o->next_pos[1]))
            goto rollback;
    }
    if (!resize_screen(screen, width, height, mmw, mmh))
        goto rollback;
    ok = TRUE;
    goto finish;

 rollback:
    for (int i = count - 1; i >= 0; i--) {
        ScaleOutput *o = &outputs[i];
        if (!set_position(rr, o->crtc, o->pos[0], o->pos[1])) {
            ErrorF("XScale failed to restore position of CRTC %lu\n",
                   (unsigned long) o->crtc->id);
            restored = FALSE;
        }
    }
    if (!apply_scale(ss, crtc, old_num, old_den)) {
        ErrorF("XScale failed to restore the previous CRTC scale\n");
        restored = FALSE;
    }
    if (!resize_screen(screen, old_w, old_h, old_mmw, old_mmh)) {
        ErrorF("XScale failed to restore the previous screen geometry\n");
        restored = FALSE;
    }
    if (rr->numOutputs != output_count)
        restored = FALSE;
    if (restored) {
        /* Discard changes from the failed attempt, preserving any RandR
         * changes that were pending before automatic scale selection. */
        rr->changed = screen_changed;
        rr->layoutChanged = layout_changed;
        rr->configChanged = config_changed;
        for (int i = 0; i < count; i++)
            outputs[i].crtc->changed = outputs[i].changed;
        for (int i = 0; i < output_count; i++)
            rr->outputs[i]->changed = changed[i];
    }

 finish:
    ss->layout_changing = FALSE;
    if (ok || !restored)
        RRCrtcChanged(crtc, TRUE);
    RRComputeContiguity(screen);
    RRScreenSizeNotify(screen);
    RRTellChanged(screen);
    XScaleDamageScreen(screen);
 out:
    free(changed);
    free(outputs);
    return ok;
}
