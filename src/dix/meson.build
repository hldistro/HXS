srcs_dix = [
    'resources/atom.c',
    'client.c',
    'resources/colormap.c',
    'resources/color.c',
    'connsetup.c',
    'resources/cursor.c',
    'input/devices.c',
    'dispatch.c',
    'display.c',
    'resources/dixfonts.c',
    'main.c',
    'dixutils.c',
    'input/enterleave.c',
    'input/events.c',
    'input/eventconvert.c',
    'extension.c',
    'resources/gc.c',
    'input/gestures.c',
    'input/getevents.c',
    'globals.c',
    'resources/glyphcurs.c',
    'input/grabs.c',
    'input/inputdev.c',
    'input/inpututils.c',
    'lookup.c',
    'resources/pixmap.c',
    'privates.c',
    'resources/property.c',
    'input/ptrveloc.c',
    'region.c',
    'registry.c',
    'resources/resource.c',
    'rpcbuf.c',
    'screen_hooks.c',
    'resources/selection.c',
    'screen.c',
    'settings.c',
    'sleepuntil.c',
    'swaprep.c',
    'swapreq.c',
    'tables.c',
    'input/touch.c',
    'window.c',
]

atom_generator = generator(
    find_program('generate-atoms'),
    output: '@BASENAME@.c',
    arguments : ['@INPUT@', '@OUTPUT@'])

builtinatoms_src = atom_generator.process('BuiltInAtoms')

dtrace_src = []
if with_dtrace
    dtrace_object = generator(dtrace,
        output: '@BASENAME@.o',
        arguments: ['-G', '-s', '@INPUT@', '-o', '@OUTPUT@']
    )

    dtrace_src += dtrace_object.process(dtrace_tmpl)
endif

dtrace_dep = declare_dependency(sources: [dtrace_src, dtrace_hdr])

libxserver_dix = static_library('xserver_dix',
    [ srcs_dix, builtinatoms_src ],
    include_directories: inc,
    dependencies: [ dtrace_dep, common_dep, ]
)

libxserver_main = static_library('xserver_main',
    'stubmain.c',
    include_directories: inc,
    dependencies: common_dep,
)

install_data(
    'protocol.txt',
    install_dir: serverconfigdir,
)
