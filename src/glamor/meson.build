srcs_glamor = [
    'glamor.c',
    'drawing/glamor_copy.c',
    'glamor_core.c',
    'drawing/glamor_dash.c',
    'glamor_egl.c',
    'glamor_font.c',
    'render/glamor_composite_glyphs.c',
    'drawing/glamor_image.c',
    'drawing/glamor_lines.c',
    'drawing/glamor_segs.c',
    'render/glamor_render.c',
    'render/glamor_gradient.c',
    'glamor_prepare.c',
    'glamor_program.c',
    'drawing/glamor_rects.c',
    'drawing/glamor_spans.c',
    'drawing/glamor_text.c',
    'glamor_transfer.c',
    'glamor_transform.c',
    'render/glamor_trapezoid.c',
    'render/glamor_triangles.c',
    'render/glamor_addtraps.c',
    'drawing/glamor_glyphblt.c',
    'drawing/glamor_points.c',
    'glamor_pixmap.c',
    'glamor_largepixmap.c',
    'render/glamor_picture.c',
    'glamor_vbo.c',
    'glamor_window.c',
    'glamor_fbo.c',
    'render/glamor_compositerects.c',
    'glamor_utils.c',
    'glamor_sync.c',
]

if build_glx
    srcs_glamor += 'glamor_glx_provider.c'
endif
if build_xv
    srcs_glamor += 'glamor_xv.c'
endif

epoxy_dep = dependency('epoxy')

glamor = static_library('glamor',
    srcs_glamor,
    include_directories: [inc],
    dependencies: [
        common_dep,
        libdrm_dep,
        epoxy_dep,
        gbm_dep,
    ],
)
