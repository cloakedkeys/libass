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
