add_library(
    bof3_core
    STATIC
    clock.cpp
    fs.cpp
    log.cpp
    memory.cpp
    strings.cpp
)
target_sources(
    bof3_core
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            arena.h
            bits.h
            clock.h
            endian.h
            fs.h
            hash.h
            log.h
            log_core.h
            math.h
            memory.h
            raii.h
            strings.h
            trace.h
)
target_link_libraries(
    bof3_core
    PUBLIC bof3_platform
    PRIVATE bof3_warnings
)
bof3_add_pch_anchor(bof3_stl_pch)
bof3_enable_stl_pch(bof3_core)
bof3_enable_release_lto(bof3_core)

add_library(bof3_platform STATIC os.cpp)
target_sources(
    bof3_platform
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES os.h
)
target_link_libraries(bof3_platform PRIVATE bof3_warnings)
bof3_reuse_pch(bof3_stl_pch bof3_platform)
bof3_enable_release_lto(bof3_platform)
if(WIN32)
    target_link_libraries(bof3_platform PRIVATE psapi)
endif()
