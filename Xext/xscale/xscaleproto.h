/* SPDX-License-Identifier: MIT OR X11
 *
 * XScale wire protocol definitions.
 */
#ifndef _XSCALEPROTO_H_
#define _XSCALEPROTO_H_

#include <X11/Xmd.h>

#define XSCALE_EXTENSION_NAME "XScale"
#define XSCALE_MAJOR_VERSION  1
#define XSCALE_MINOR_VERSION  1

/* Request opcodes */
#define X_XScaleQueryVersion       0
#define X_XScaleSetCrtcScale       1
#define X_XScaleGetCrtcScale       2
#define X_XScaleSelectInput        3
#define X_XScaleSetWindowMode      4
#define X_XScaleSetClientScale     5
#define X_XScaleRegisterCompositor 6
#define X_XScaleGetWindowInfo      7
#define X_XScalePresentCrtcPixmap  8
#define XScaleNumberRequests       9

/* Events */
#define XScaleNotify               0
#define XScaleNumberEvents         1

/* Event masks */
#define XScaleNotifyMask           (1L << 0)

/* Errors */
#define XScaleNumberErrors         0

/* Window scaling modes */
#define XSCALE_MODE_LEGACY_1X      0
#define XSCALE_MODE_CLIENT_VIRT    1
#define XSCALE_MODE_AWARE          2

/* Present flags */
#define XSCALE_PRESENT_FLAG_IN_FENCE (1U << 0)
/* 1.1: request a sync_file signalling retirement of the previous frame. */
#define XSCALE_PRESENT_FLAG_OUT_FENCE (1U << 1)

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD16 majorVersion;
    CARD16 minorVersion;
} xXScaleQueryVersionReq;
#define sz_xXScaleQueryVersionReq 8

typedef struct {
    BYTE type;
    BYTE pad1;
    CARD16 sequenceNumber;
    CARD32 length;
    CARD16 majorVersion;
    CARD16 minorVersion;
    CARD32 pad2;
    CARD32 pad3;
    CARD32 pad4;
    CARD32 pad5;
    CARD32 pad6;
} xXScaleQueryVersionReply;
#define sz_xXScaleQueryVersionReply 32

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 crtc;
    CARD16 num;
    CARD16 den;
} xXScaleSetCrtcScaleReq;
#define sz_xXScaleSetCrtcScaleReq 12

typedef struct {
    BYTE type;
    CARD8 status;
    CARD16 sequenceNumber;
    CARD32 length;
    CARD16 num;
    CARD16 den;
    INT16 logicalX;
    INT16 logicalY;
    CARD16 logicalW;
    CARD16 logicalH;
    CARD16 physW;
    CARD16 physH;
    CARD32 pad1;
    CARD32 pad2;
} xXScaleCrtcScaleReply;
#define sz_xXScaleCrtcScaleReply 32

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 crtc;
} xXScaleGetCrtcScaleReq;
#define sz_xXScaleGetCrtcScaleReq 8

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 window;
    CARD32 mask;
} xXScaleSelectInputReq;
#define sz_xXScaleSelectInputReq 12

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 window;
    CARD8 mode;
    CARD8 pad1;
    CARD16 fixedNum;
    CARD16 fixedDen;
    CARD16 pad2;
} xXScaleSetWindowModeReq;
#define sz_xXScaleSetWindowModeReq 16

typedef struct {
    BYTE type;
    CARD8 status;
    CARD16 sequenceNumber;
    CARD32 length;
    CARD16 scaleNum;
    CARD16 scaleDen;
    CARD16 backingW;
    CARD16 backingH;
    CARD8 mode;
    CARD8 autoScale;
    CARD16 pad1;
    CARD32 pad2;
    CARD32 pad3;
    CARD32 pad4;
} xXScaleAckReply;
#define sz_xXScaleAckReply 32

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 target;
    CARD16 num;
    CARD16 den;
} xXScaleSetClientScaleReq;
#define sz_xXScaleSetClientScaleReq 12

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 window;
    CARD8 enable;
    CARD8 pad1;
    CARD16 pad2;
} xXScaleRegisterCompositorReq;
#define sz_xXScaleRegisterCompositorReq 12

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 window;
} xXScaleGetWindowInfoReq;
#define sz_xXScaleGetWindowInfoReq 8

typedef struct {
    BYTE type;
    CARD8 mode;
    CARD16 sequenceNumber;
    CARD32 length;
    INT16 logicalX;
    INT16 logicalY;
    CARD16 logicalW;
    CARD16 logicalH;
    CARD16 backingW;
    CARD16 backingH;
    CARD16 scaleNum;
    CARD16 scaleDen;
    CARD8 redirectActive;
    CARD8 autoScale;
    CARD16 pad1;
    CARD32 pad2;
} xXScaleGetWindowInfoReply;
#define sz_xXScaleGetWindowInfoReply 32

typedef struct {
    CARD8 reqType;
    CARD8 scaleReqType;
    CARD16 length;
    CARD32 crtc;
    CARD32 pixmap;
    CARD32 damage;
    CARD32 targetMscLo;
    CARD32 targetMscHi;
    CARD32 flags;
} xXScalePresentCrtcPixmapReq;
#define sz_xXScalePresentCrtcPixmapReq 28

typedef struct {
    BYTE type;
    CARD8 nfd;                 /* 0 for all 1.0 requests, formerly Success */
    CARD16 sequenceNumber;
    CARD32 length;
    CARD8 hasReleaseFence;
    CARD8 status;
    CARD16 pad2;
    CARD32 pad3;
    CARD32 pad4;
    CARD32 pad5;
    CARD32 pad6;
    CARD32 pad7;
} xXScalePresentCrtcPixmapReply;
#define sz_xXScalePresentCrtcPixmapReply 32

typedef struct {
    CARD8 type;
    CARD8 pad1;
    CARD16 sequenceNumber;
    CARD32 window;
    CARD32 crtc;
    CARD16 scaleNum;
    CARD16 scaleDen;
    CARD16 backingW;
    CARD16 backingH;
    CARD16 logicalW;
    CARD16 logicalH;
    INT16 logicalX;
    INT16 logicalY;
    CARD32 pad2;
} xXScaleNotifyEvent;
#define sz_xXScaleNotifyEvent 32

#endif /* _XSCALEPROTO_H_ */
