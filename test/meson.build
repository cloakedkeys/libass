test_src = files('test.c')

libass_test = executable(
    'libass_test',
    test_src,
    install: false,
    include_directories: incs,
    dependencies: deps + png_deps,
    link_with: libass_for_tools,
)

test('renderers', executable(
    'test_renderers',
    files('renderers.c'),
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_with: libass_for_tools,
), args: join_paths(meson.current_source_dir(), '..', 'compare', 'test'))
