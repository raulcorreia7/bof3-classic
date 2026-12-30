add_library(
    bof3_core
    STATIC
    fs.cpp
    os.cpp
)
target_sources(
    bof3_core
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            bits.h
            endian.h
            fs.h
            log.h
            os.h
            strings.h
)
target_link_libraries(
    bof3_core
    PRIVATE bof3_warnings
)
if(WIN32)
    target_link_libraries(bof3_core PRIVATE psapi)
endif()
bof3_add_pch_anchor(bof3_stl_pch)
bof3_enable_stl_pch(bof3_core)
bof3_enable_release_lto(bof3_core)
