add_library(
    bof3_frontend
    STATIC
    audio_out.cpp
    host.cpp
    pad_input.cpp
    software_video.cpp
    gpu_sdl3_device.cpp
    gpu_sdl3_draw.cpp
    gpu_sdl3_present.cpp
    gpu_sdl3_texcache.cpp
    gpu_sdl3_vram.cpp
)
target_sources(
    bof3_frontend
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            audio_out.h
            host.h
            pad_input.h
            video_sdl3.h
)
target_link_libraries(
    bof3_frontend
    PUBLIC bof3_psx bof3_core
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3-static
        bof3_warnings
)
target_include_directories(bof3_frontend PUBLIC "${PROJECT_SOURCE_DIR}/src")
include("${PROJECT_SOURCE_DIR}/cmake/Shaders.cmake")
target_include_directories(bof3_frontend BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_frontend PRIVATE -Wno-array-bounds)
endif()
