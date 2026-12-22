project('libmspack', 'c', version: '0.11alpha')

lzx_decoder = shared_library(
    'lzx_decoder',
    ['decoder.c', 'mspack/lzxd.c', 'mspack/system.c'],
    include_directories: include_directories('mspack'),
    native: true,
    install: false,
    override_options: ['unity=off'],
)
