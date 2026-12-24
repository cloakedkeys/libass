compare_src = files(
    'compare.c',
    'image.c',
)

libass_compare = executable(
    'compare',
    compare_src,
    install: false,
    include_directories: incs,
    dependencies: deps + png_deps,
    objects: libass.extract_all_objects(recursive: true),
    link_with: libass_link_with,
)

test('compare-color', libass_compare,
     args: ['-c', '-p', '1', '-i', join_paths(meson.current_source_dir(), 'test', 'color')])
if dependency('harfbuzz').version().version_compare('>=7.0.0')
    test('compare-colr', libass_compare,
         args: ['-c', '-p', '1', '-i', join_paths(meson.current_source_dir(), 'test', 'colr')])
endif

art_samples = get_option('art-samples')
if art_samples != ''
    dir = join_paths(art_samples, 'regression')
    test('art-compare', files(join_paths(dir, 'run-all.sh'))[0], workdir: dir, args: [libass_compare], depends: [libass_compare])
endif
