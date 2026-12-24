test_src = files('test.c')

libass_test = executable(
    'libass_test',
    test_src,
    install: false,
    include_directories: incs,
    dependencies: deps + png_deps,
    link_with: libass_for_tools,
)

test('rasterizer', executable(
    'test_rasterizer',
    files('rasterizer.c') + config_h,
    install: false,
    include_directories: incs,
    dependencies: deps,
    objects: libass.extract_all_objects(recursive: true),
    link_with: libass_link_with,
))
