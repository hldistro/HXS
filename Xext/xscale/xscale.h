/* SPDX-License-Identifier: MIT OR X11
 *
 * Internal header for Xext/xscale.
 */
#ifndef _XSCALE_H_
#define _XSCALE_H_

#include "include/xscale_priv.h"
#include "xscaleproto.h"

typedef struct _ScaleSubscriberRec {
    struct xorg_list entry;
    ClientPtr client;
    WindowPtr pWin;
    CARD32 mask;
    XID id;
} ScaleSubscriberRec, *ScaleSubscriberPtr;

extern RESTYPE XScaleSubType;
extern int XScaleEventBase;
extern int XScaleErrorBase;
extern DevPrivateKeyRec xscaleScreenPrivKeyRec;
extern DevPrivateKeyRec xscaleWindowPrivKeyRec;
extern DevPrivateKeyRec xscaleClientPrivKeyRec;

int XScaleSetClientScale(ClientPtr client, CARD16 num, CARD16 den);
int XScaleAddSubscriber(ClientPtr client, WindowPtr pWin, CARD32 mask);
void XScaleRemoveWindowSubscribers(WindowPtr pWin);
Bool XScaleRegisterCompositor(ClientPtr client, WindowPtr pRoot, Bool enable);
int XScaleDispatchPresentCrtcPixmap(ClientPtr client,
                                    RRCrtcPtr crtc,
                                    PixmapPtr pixmap,
                                    RegionPtr damage,
                                    int in_fence_fd,
                                    CARD64 target_msc,
                                    int *out_fence_fd);

void XScaleProtoExtensionInit(void);

#endif /* _XSCALE_H_ */
