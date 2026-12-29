add_library(
    bof3_classic_io
    STATIC
    window/host.cpp
    window/shared_library.cpp
    audio/audio_out.cpp
    input/pad_input.cpp
)
target_sources(
    bof3_classic_io
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            window/host.h
            window/host_events.h
            window/shared_library.h
            audio/audio_out.h
            input/pad_input.h
)
target_link_libraries(
    bof3_classic_io
    PUBLIC bof3_classic_video bof3_psx bof3_core
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_classic_io PUBLIC "${PROJECT_SOURCE_DIR}/src")
bof3_reuse_pch(bof3_psx bof3_classic_io)
bof3_enable_release_lto(bof3_classic_io)
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_classic_io PRIVATE -Wno-array-bounds)
endif()

add_library(
    bof3_classic_video
    STATIC
    video/psx_raster.cpp
    video/sdl_presenter.cpp
    video/gpu_sdl3_device.cpp
    video/gpu_sdl3_draw.cpp
    video/gpu_sdl3_present.cpp
    video/gpu_sdl3_vram.cpp
)
target_sources(
    bof3_classic_video
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            video/video.h
            video/psx_raster.h
    PRIVATE
        FILE_SET internal_headers
        TYPE HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES video/gpu_sdl3_internal.h
)
target_link_libraries(
    bof3_classic_video
    PUBLIC bof3_psx bof3_core
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_classic_video PUBLIC "${PROJECT_SOURCE_DIR}/src")
bof3_reuse_pch(bof3_psx bof3_classic_video)
bof3_enable_release_lto(bof3_classic_video)
bof3_add_shaders(bof3_classic_video)
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_classic_video PRIVATE -Wno-array-bounds)
endif()

if(BOF3_ANDROID_APP)
    find_package(ZLIB REQUIRED)
else()
    find_package(ZLIB QUIET)
endif()

if(BOF3_ANDROID_APP OR ZLIB_FOUND)
    add_library(bof3_android_disc STATIC android/disc_import.cpp)
    target_sources(
        bof3_android_disc
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES android/disc_import_abi.h
    )
    target_link_libraries(
        bof3_android_disc
        PUBLIC bof3_core
        PRIVATE ZLIB::ZLIB bof3_warnings
    )
    target_include_directories(bof3_android_disc PUBLIC "${PROJECT_SOURCE_DIR}/src")
    bof3_reuse_pch(bof3_stl_pch bof3_android_disc)
    bof3_enable_release_lto(bof3_android_disc)

    if(BUILD_TESTING)
        add_executable(
            android_disc_import_test
            "${PROJECT_SOURCE_DIR}/tests/platform/android_disc_import_test.cpp"
        )
        bof3_disable_ipo(android_disc_import_test)
        set_target_properties(
            android_disc_import_test
            PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
        )
        target_link_libraries(
            android_disc_import_test
            PRIVATE bof3_android_disc ZLIB::ZLIB bof3_warnings
        )
        bof3_reuse_pch(bof3_stl_pch android_disc_import_test)
        add_test(NAME android_disc_import_test COMMAND android_disc_import_test)
    endif()
else()
    message(STATUS "ZLIB not found; skipping bof3_android_disc host target and test.")
endif()
