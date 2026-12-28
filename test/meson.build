test_src = files('test.c')

libass_test = executable(
    'libass_test',
    test_src,
    install: false,
    include_directories: incs,
    dependencies: deps + png_deps,
    link_with: libass_for_tools,
)

compare_test_dir = join_paths(meson.current_source_dir(), '..', 'compare', 'test')

# Public-API unit tests (name, needs compare/test data dir)
public_tests = [
    ['compositor',    true],
    ['load_file',     false],
    ['color_headers', false],
    ['deep_colors',   true],
    ['event_order',   true],
    ['hdr_to_sdr',    true],
    ['renderers',     true],
    ['role_format',   true],
    ['role_size',     true],
    ['roles',         true],
    ['symbols',       true],
    ['stacked_blur',  true],
]

foreach t : public_tests
    t_name = t[0]
    t_exe = executable(
        'test_' + t_name,
        files(t_name + '.c'),
        install: false,
        include_directories: incs,
        dependencies: deps,
        link_with: libass_for_tools,
    )
    if t[1]
        test(t_name, t_exe, args: compare_test_dir)
    else
        test(t_name, t_exe)
    endif
endforeach

# Internal unit tests linking against libass object files directly
internal_tests = [
    'rasterizer',
    'cache',
    'distance_field',
    'translucent',
]

foreach t_name : internal_tests
    test(t_name, executable(
        'test_' + t_name,
        files(t_name + '.c') + config_h,
        install: false,
        include_directories: incs,
        dependencies: deps,
        objects: libass.extract_all_objects(recursive: true),
        link_with: libass_link_with,
    ))
endforeach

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
