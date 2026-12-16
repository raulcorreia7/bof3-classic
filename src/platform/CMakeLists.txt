add_library(
    bof3_host
    STATIC
    window/host.cpp
    window/shared_library.cpp
    audio/audio_out.cpp
    input/pad_input.cpp
    video/software_video.cpp
    video/gpu_sdl3_device.cpp
    video/gpu_sdl3_draw.cpp
    video/gpu_sdl3_present.cpp
    video/gpu_sdl3_vram.cpp
)
target_sources(
    bof3_host
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            window/host.h
            window/host_events.h
            window/shared_library.h
            audio/audio_out.h
            input/pad_input.h
            video/video.h
)
target_link_libraries(
    bof3_host
    PUBLIC bof3_psx bof3_core
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3-static
        bof3_warnings
)
target_include_directories(bof3_host PUBLIC "${PROJECT_SOURCE_DIR}/src")
include("${PROJECT_SOURCE_DIR}/cmake/Shaders.cmake")
target_include_directories(bof3_host BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(BOF3_ENABLE_BGFX)
    target_link_libraries(bof3_host PRIVATE bgfx bx)
    target_compile_definitions(bof3_host PRIVATE BOF3_HAS_BGFX=1)
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_host PRIVATE -Wno-array-bounds)
endif()
