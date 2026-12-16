# Optional offline bgfx backend (requires local bgfx, bx, bimg, and bgfx.cmake checkouts).
set(
    BGFX_SOURCE_ROOT
    "${PROJECT_SOURCE_DIR}/third_party"
    CACHE PATH
    "Directory containing local bgfx, bx, bimg and bgfx.cmake checkouts"
)

block()
    foreach(dep IN ITEMS bx bimg bgfx)
        string(TOUPPER "${dep}" name)
        set(${name}_DIR "${BGFX_SOURCE_ROOT}/${dep}")
        if(NOT EXISTS "${${name}_DIR}/include/${dep}/${dep}.h")
            message(FATAL_ERROR "Missing ${dep} under BGFX_SOURCE_ROOT=${BGFX_SOURCE_ROOT}")
        endif()
    endforeach()
    if(NOT EXISTS "${BGFX_SOURCE_ROOT}/bgfx.cmake/CMakeLists.txt")
        message(FATAL_ERROR "Missing bgfx.cmake under BGFX_SOURCE_ROOT=${BGFX_SOURCE_ROOT}")
    endif()
    set(BX_AMALGAMATED ON)
    set(BGFX_AMALGAMATED ON)
    set(BIMG_CONFIG_DECODE_ENABLE OFF)
    set(BIMG_CONFIG_PARSE_ENABLE OFF)
    set(BGFX_BUILD_TOOLS OFF)
    set(BGFX_BUILD_EXAMPLES OFF)
    set(BGFX_BUILD_TESTS OFF)
    set(BGFX_INSTALL OFF)
    set(BGFX_CUSTOM_TARGETS OFF)
    set(BGFX_CONFIG_VIDEO OFF)
    add_subdirectory(
        "${BGFX_SOURCE_ROOT}/bgfx.cmake"
        "${CMAKE_BINARY_DIR}/third_party/bgfx"
        EXCLUDE_FROM_ALL
        SYSTEM
    )
    if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        foreach(dep IN ITEMS bx bimg bgfx)
            target_compile_options(${dep} PRIVATE -fno-gnu-unique)
        endforeach()
    endif()
endblock()
