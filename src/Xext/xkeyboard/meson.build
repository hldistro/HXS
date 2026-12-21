srcs_xkb = [
    'ddx/ddxBeep.c',
    'ddx/ddxCtrls.c',
    'ddx/ddxLEDs.c',
    'ddx/ddxLoad.c',
    'maprules.c',
    'xkmread.c',
    'xkbtext.c',
    'xkbfmisc.c',
    'xkbout.c',
    'xkb.c',
    'xkbUtils.c',
    'xkbEvents.c',
    'xkbAccessX.c',
    'xkbLEDs.c',
    'xkbInit.c',
    'xkbActions.c',
    'xkbPrKeyEv.c',
    'XKBMisc.c',
    'XKBAlloc.c',
    'XKBGAlloc.c',
    'XKBMAlloc.c',
]

libxserver_xkeyboard = static_library('xserver_xkeyboard',
    srcs_xkb,
    include_directories: inc,
    dependencies: common_dep,
)

srcs_xkb_stubs = [
    'ddx/ddxKillSrv.c',
    'ddx/ddxPrivate.c',
    'ddx/ddxVT.c',
]

libxserver_xkeyboard_stubs = static_library('xserver_xkeyboard_stubs',
    srcs_xkb_stubs,
    include_directories: inc,
    dependencies: common_dep,
)
