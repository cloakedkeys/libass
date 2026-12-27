test_src = files('test.c')

libass_test = executable(
    'libass_test',
    test_src,
    install: false,
    include_directories: incs,
    dependencies: deps + png_deps,
    link_with: libass_for_tools,
)

libass_test_compositor = executable(
    'test_compositor',
    files('compositor.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
)

test('compositor', libass_test_compositor, args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('rasterizer', executable(
    'test_rasterizer',
    files('rasterizer.c') + config_h,
    install: false,
    include_directories: incs,
    dependencies: deps,
    objects: libass.extract_all_objects(recursive: true),
    link_with: libass_link_with,
))

test('cache', executable(
    'test_cache',
    files('cache.c') + config_h,
    install: false,
    include_directories: incs,
    dependencies: deps,
    objects: libass.extract_all_objects(recursive: true),
    link_with: libass_link_with,
))

test('load_file', executable(
    'test_load_file',
    files('load_file.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
))

test('color_headers', executable(
    'test_color_headers',
    files('color_headers.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
))

test('deep_colors', executable(
    'test_deep_colors',
    files('deep_colors.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('distance_field', executable(
    'test_distance_field',
    files('distance_field.c') + config_h,
    install: false,
    include_directories: incs,
    dependencies: deps,
    objects: libass.extract_all_objects(recursive: true),
    link_with: libass_link_with,
))

test('event_order', executable(
    'test_event_order',
    files('event_order.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('hdr_to_sdr', executable(
    'test_hdr_to_sdr',
    files('hdr_to_sdr.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('renderers', executable(
    'test_renderers',
    files('renderers.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('role_format', executable(
    'test_role_format',
    files('role_format.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('role_size', executable(
    'test_role_size',
    files('role_size.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('roles', executable(
    'test_roles',
    files('roles.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('symbols', executable(
    'test_symbols',
    files('symbols.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

test('translucent', executable(
    'test_translucent',
    files('translucent.c') + config_h,
    install: false,
    include_directories: incs,
    dependencies: deps,
    objects: libass.extract_all_objects(recursive: true),
    link_with: libass_link_with,
))

test('stacked_blur', executable(
    'test_stacked_blur',
    files('stacked_blur.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))

if add_languages('cpp', native: false, required: false)
    test('headers_cpp', executable(
        'test_headers_cpp',
        files('headers_cpp.cpp'),
        install: false,
        include_directories: incs,
        dependencies: deps,
        link_with: libass_for_tools,
    ))
endif
