fuzz_src = files(
    'fuzz.c',
    'writeout.c',
)

add_languages(get_option('fuzz-link-language'), native: false)

libass_fuzz = executable(
    'fuzz',
    fuzz_src,
    install: false,
    include_directories: incs,
    dependencies: deps,
    link_args: get_option('fuzz-link-args'),
    link_language: get_option('fuzz-link-language'),
    link_with: libass_for_tools,
)

foreach name : ['color', 'colr']
    dir = join_paths(meson.current_source_dir(), '..', 'compare', 'test', name)
    # Sanitizers make this very slow, in particular with NEON
    test('fuzz-' + name, libass_fuzz, args: ['-q', '-f', dir, join_paths(dir, name + '.ass')], timeout: 180)
endforeach

art_samples = get_option('art-samples')
if art_samples != ''
    dir = join_paths(art_samples, 'crash')
    test('art-fuzz', files(join_paths(dir, 'run-all.sh'))[0], workdir: dir, args: [libass_fuzz], depends: [libass_fuzz])
endif
