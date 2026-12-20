vfb_sources = files(
    'InitInput.c',
    'InitOutput.c',
    '../../mi/miinitext.c',
    '../../mi/miinitext.h',
    '../stubs/ddxBeforeReset.c',
)

vfb_glamor = []
if build_glamor
    vfb_glamor += glamor
endif

vfb_link = [
    vfb_glamor,
    libxserver_main,
    libxserver_fb,
    libxserver,
    libxserver_xkeyboard_stubs,
    libxserver_xi_stubs,
    libxserver_glx,
    libglxvnd,
]

xvfb_server = executable(
    'Xvfb',
    vfb_sources,
    include_directories: inc,
    dependencies: common_dep,
    link_with: vfb_link,
    install: true,
)

install_man(configure_file(
    input: 'man/Xvfb.man',
    output: 'Xvfb.1',
    configuration: manpage_config,
))
