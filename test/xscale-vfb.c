/* SPDX-License-Identifier: MIT OR X11
 *
 * Test-only Xvfb driver. Present into a client-readable scratch pixmap
 * instead of a DRM framebuffer, using the same compositor and accumulated
 * desktop damage as modesetting. No test entry points in the installed DDX.
 */
#include <dix-config.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "dix/dix_priv.h"
#include "dix/screen_hooks_priv.h"
#include "include/damage.h"
#include "include/present.h"
#include "include/scrnintstr.h"
#include "include/xscale_priv.h"
#include "os/client_priv.h"
#include "os/osdep.h"
#include "Xext/randr/randrstr_priv.h"

static DamagePtr dirty[2];
static uint64_t current_msc;
static int connections[3][2];
static Bool simulate_scanout, simulate_uhd, simulate_failure;
static RRScreenSetSizeProcPtr resize_screen;
static int resize_stage;

/* Reject one shrink after the neighbour has moved, then reject a scale
 * change after the root has grown. Both cases require real rollback. */
static Bool
test_resize(ScreenPtr screen, CARD16 width, CARD16 height, CARD32 mmw, CARD32 mmh)
{
    if (width == 2880 && resize_stage == 0) {
        if (rrGetScrPriv(screen)->crtcs[1]->x != 960)
            FatalError("Neighbour did not move before shrink\n");
        resize_stage = 1;
        return FALSE;
    }
    if (width == 2880 && resize_stage == 1)
        resize_stage = 2;
    /* A legacy rrSetConfig driver reports success without resizing. */
    if (width == 3840 && resize_stage == 3) {
        resize_stage = 4;
        return TRUE;
    }
    return resize_screen(screen, width, height, mmw, mmh);
}

static Bool
test_sync(ScreenPtr screen, RRCrtcPtr crtc)
{
    if (resize_stage == 2 && crtc->scale_num == crtc->scale_den) {
        if (screen->width != 3840)
            FatalError("Root did not grow before scale change\n");
        resize_stage = 3;
        return FALSE;
    }
    return TRUE;
}

static void
init_failure(CallbackListPtr *list, void *closure, void *data)
{
    ScreenPtr screen = data;
    rrScrPrivPtr rr = rrGetScrPriv(screen);
    resize_screen = rr->rrScreenSetSize;
    rr->rrScreenSetSize = test_resize;
    XScaleRegisterDriverHooks(screen, test_sync, NULL);
}

/* Drive the actual Present queues. Only the DRM completion interrupt is
 * replaced with a deferred event in this single-screen fixture. */
static RRCrtcPtr
covering_crtc(WindowPtr window)
{
    return rrGetScrPriv(window->drawable.pScreen)->crtcs[1];
}

static int
get_msc(RRCrtcPtr crtc, uint64_t *ust, uint64_t *msc)
{
    *msc = current_msc;
    *ust = current_msc * 16667;
    return Success;
}

static Bool
complete(ClientPtr client, void *closure)
{
    uint64_t *event = closure;
    current_msc = max(current_msc + 1, event[1]);
    present_event_notify(event[0], current_msc * 16667, current_msc);
    free(event);
    return TRUE;
}

static Bool
schedule(uint64_t id, uint64_t msc)
{
    uint64_t *event = calloc(2, sizeof(*event));
    if (!event)
        return FALSE;
    event[0] = id;
    event[1] = msc;
    if (!QueueWorkProc(complete, serverClient, event)) {
        free(event);
        return FALSE;
    }
    return TRUE;
}

static Bool
queue_vblank(RRCrtcPtr crtc, uint64_t id, uint64_t msc)
{
    return schedule(id, msc) ? Success : BadAlloc;
}

static void
abort_vblank(RRCrtcPtr crtc, uint64_t id, uint64_t msc)
{
    /* Present ignores completions for a removed event. */
}

static Bool
flip(RRCrtcPtr crtc, uint64_t id, uint64_t msc, PixmapPtr pixmap, Bool sync)
{
    return pixmap && schedule(id, msc);
}

static void
unflip(ScreenPtr screen, uint64_t id)
{
    if (!schedule(id, current_msc + 1))
        FatalError("Cannot schedule test unflip\n");
}

static void
choose_scale(RRCrtcPtr crtc, CARD16 *num, CARD16 *den)
{
    /* The same 23-inch panel yields 96 DPI at FHD and 192 DPI at UHD. */
    XScaleChooseScale(crtc->mode->mode.width, crtc->mode->mode.height,
                      simulate_uhd ? 508 : 254, simulate_uhd ? 286 : 143, num, den);
}

static Bool
capture(ScreenPtr screen, RRCrtcPtr crtc, PixmapPtr pixmap, RegionPtr damage,
        int fence, CARD64 msc, int *release)
{
    char tag;
    if (fence >= 0 && (read(fence, &tag, 1) != 1 || tag != 'x'))
        return FALSE;
    DamagePtr changes = dirty[crtc == rrGetScrPriv(screen)->crtcs[1]];
    if (!changes || !XScaleBypassRootComposite(screen) ||
        !XScaleCompositeCrtc(pixmap, DamageRegion(changes), crtc->x, crtc->y,
                             crtc->scale_num, crtc->scale_den))
        return FALSE;

    DamageEmpty(changes);
    if (release) {
        int pipefd[2];
        if (pipe(pipefd) || write(pipefd[1], "r", 1) != 1)
            FatalError("Cannot create simulated release fence\n");
        close(pipefd[1]);
        *release = pipefd[0];
    }
    return TRUE;
}

static void
close_screen(CallbackListPtr *list, ScreenPtr screen, void *data)
{
    for (int i = 0; i < ARRAY_SIZE(dirty); i++) {
        DamageUnregister(dirty[i]);
        DamageDestroy(dirty[i]);
        dirty[i] = NULL;
    }
}

static void
init_scanout(CallbackListPtr *list, void *closure, void *data)
{
    ScreenPtr screen = data;
    PixmapPtr root = screen->GetScreenPixmap(screen);

    for (int i = 0; i < ARRAY_SIZE(dirty); i++) {
        dirty[i] = DamageCreate(NULL, NULL, DamageReportNone, TRUE, screen, root);
        if (!dirty[i])
            FatalError("Cannot track test scanout damage\n");
        DamageRegister(&root->drawable, dirty[i]);
    }
    dixScreenHookClose(screen, close_screen);
    XScaleRegisterDriverHooks(screen, NULL, capture);
    XScaleGetScreenPriv(screen)->choose_crtc_scale = choose_scale;
    XScaleSetBuiltinScanout(screen, TRUE);
}

void __real_InitOutput(int argc, char **argv);
void __wrap_InitOutput(int argc, char **argv);

/* Dispatch initializes the free client indices after root window setup. */
static Bool
connect_clients(ClientPtr client, void *closure)
{
    for (int i = 0; i < 3; i++)
        if (!AddClientOnOpenFD(connections[i][0]))
            FatalError("Cannot attach test client\n");
    return TRUE;
}

void
__wrap_InitOutput(int argc, char **argv)
{
    __real_InitOutput(argc, argv);
    if (!QueueWorkProc(connect_clients, serverClient, NULL))
        FatalError("Cannot register test clients\n");
    if (simulate_failure && !AddCallback(&PostInitRootWindowCallback, init_failure, NULL))
        FatalError("Cannot register test driver\n");
    if (!simulate_scanout)
        return;

    present_screen_info_rec present = {
        .version = 1,
        .get_crtc = covering_crtc,
        .get_ust_msc = get_msc,
        .queue_vblank = queue_vblank,
        .abort_vblank = abort_vblank,
        .flip = flip,
        .unflip = unflip,
    };
    if (!present_screen_init(screenInfo.screens[0], &present))
        FatalError("Cannot register test Present driver\n");
    if (!AddCallback(&PostInitRootWindowCallback, init_scanout, NULL))
        FatalError("Cannot register test scanout\n");
}

/* Run each server on private, already connected streams. This needs neither
 * a free display number nor permission to create a listening X socket. */
int
main(int argc, char **argv, char **envp)
{
    if (argc < 3)
        return 1;
    simulate_failure = !strcmp(argv[2], "transaction");
    simulate_uhd = !strcmp(argv[2], "uhd");
    simulate_scanout = simulate_uhd || !strcmp(argv[2], "scanout") || !strcmp(argv[2], "present") ||
                       !strcmp(argv[2], "seam") || !strcmp(argv[2], "argb") ||
                       !strcmp(argv[2], "fractional") || !strcmp(argv[2], "mixed");
    for (int i = 0; i < 3; i++)
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, connections[i]))
            FatalError("Cannot create X client connection: %s\n", strerror(errno));
    pid_t child = fork();
    if (child == -1)
        FatalError("Cannot fork test client: %s\n", strerror(errno));
    if (!child) {
        char fds[3][16];
        for (int i = 0; i < 3; i++) {
            close(connections[i][0]);
            snprintf(fds[i], sizeof(fds[i]), "%d", connections[i][1]);
        }
        execl(argv[1], argv[1], argv[2], fds[0], fds[1], fds[2], (char *) NULL);
        perror("exec xscale-client");
        _exit(1);
    }
    for (int i = 0; i < 3; i++)
        close(connections[i][1]);
    NoListenAll = TRUE;
    /* Keep the XKB scratch filenames distinct in parallel runs. */
    char display_name[32];
    snprintf(display_name, sizeof(display_name), ":%ld", (long) getpid());
    argv[1] = argv[0];
    argv[2] = display_name;
    int rc = dix_main(argc - 1, argv + 1, envp);
    int status;
    pid_t ret;
    do {
        ret = waitpid(child, &status, 0);
    } while (ret == -1 && errno == EINTR);
    return rc || ret != child || !WIFEXITED(status) || WEXITSTATUS(status);
}
