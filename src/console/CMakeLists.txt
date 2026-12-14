# Clean-room fixed-width PsyQ compatibility headers (header-only INTERFACE target).
add_library(bof3_psyq_compat INTERFACE)
target_include_directories(
    bof3_psyq_compat
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/psyq"
)

set(_psx_sources
    bus/address_space.cpp
    bus/arena.cpp
    spu/resampler.cpp
    cdrom/cd.cpp
    cdrom/cd_xa.cpp
    ../formats/xa_decoder.cpp
    bus/console.cpp
    cdrom/disc.cpp
    cdrom/disc_cue.cpp
    cdrom/disc_tree.cpp
    memcard.cpp
    spu/spu.cpp
)

set(_psx_headers
    bus/address_space.h
    bus/arena.h
    cdrom/bcd.h
    spu/resampler.h
    cdrom/cd.h
    cdrom/cd_xa.h
    ../formats/xa_decoder.h
    bus/console.h
    cdrom/disc.h
    memcard.h
    pad_bits.h
    spu/spu.h
    kernel/vsync.h
)

if(BOF3_HAS_SDL)
    list(
        APPEND _psx_sources
        spu/audio.cpp
        bus/events.cpp
        gpu/gpu.cpp
        gpu/gpu_primitives.cpp
        kernel/kernel.cpp
        cdrom/movie.cpp
        kernel/psyq_ext.cpp
        psyq_module_exports.c
        kernel/vsync.cpp
    )
    list(
        APPEND _psx_headers
        spu/audio.h
        kernel/kernel.h
        cdrom/movie.h
        kernel/psyq_ext.h
        gpu/video.h
    )
endif()

add_library(bof3_psx STATIC ${_psx_sources})
target_sources(
    bof3_psx
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_psx_headers}
)
target_link_libraries(
    bof3_psx
    PUBLIC bof3_core
    PRIVATE bof3_warnings
)
if(BOF3_HAS_SDL)
    target_link_libraries(
        bof3_psx
        PRIVATE
            bof3_psx_backend_headers
            bof3_minicoro
    )
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_psx PRIVATE -Wno-array-bounds)
endif()
