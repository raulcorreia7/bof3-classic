add_library(bof3_raster STATIC video/psx_raster.cpp generic_platform.cpp)
target_sources(
    bof3_raster
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            platform.h
            video/video.h
            video/psx_raster.h
)
target_link_libraries(
    bof3_raster
    PUBLIC bof3_psx bof3_core
    PRIVATE bof3_warnings
)
target_include_directories(bof3_raster PUBLIC "${PROJECT_SOURCE_DIR}/src")
bof3_reuse_pch(bof3_stl_pch bof3_raster)
bof3_enable_release_lto(bof3_raster)
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_raster PRIVATE -Wno-array-bounds)
endif()

if(BOF3_PLATFORM_SDL)
    add_library(
        bof3_sdl_video
        STATIC
        video/sdl_presenter.cpp
        video/gpu_sdl3.cpp
    )
    target_sources(
        bof3_sdl_video
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES video/sdl_video_internal.h
    )
    target_link_libraries(
        bof3_sdl_video
        PUBLIC bof3_raster
        PRIVATE SDL3::SDL3 bof3_warnings
    )
    target_include_directories(bof3_sdl_video PUBLIC "${PROJECT_SOURCE_DIR}/src")
    bof3_reuse_pch(bof3_stl_pch bof3_sdl_video)
    bof3_enable_release_lto(bof3_sdl_video)
    bof3_add_shaders(bof3_sdl_video)
    if(WIN32 AND NOT MSVC)
        target_compile_options(bof3_sdl_video PRIVATE -Wno-array-bounds)
    endif()

    add_library(
        bof3_sdl_platform
        STATIC
        sdl_platform.cpp
        audio/audio_out.cpp
        input/pad_input.cpp
    )
    target_sources(
        bof3_sdl_platform
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES
                sdl_platform.h
                audio/audio_out.h
                input/pad_input.h
    )
    target_link_libraries(
        bof3_sdl_platform
        PUBLIC bof3_sdl_video bof3_raster bof3_psx bof3_core
        PRIVATE SDL3::SDL3 bof3_warnings
    )
    target_include_directories(bof3_sdl_platform PUBLIC "${PROJECT_SOURCE_DIR}/src")
    bof3_reuse_pch(bof3_stl_pch bof3_sdl_platform)
    bof3_enable_release_lto(bof3_sdl_platform)
    if(WIN32 AND NOT MSVC)
        target_compile_options(bof3_sdl_platform PRIVATE -Wno-array-bounds)
    endif()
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
        bof3_apply_runtime_link_options(android_disc_import_test)
        bof3_reuse_pch(bof3_stl_pch android_disc_import_test)
        add_test(NAME android_disc_import_test COMMAND android_disc_import_test)
    endif()
else()
    message(STATUS "ZLIB not found; skipping bof3_android_disc host target and test.")
endif()
