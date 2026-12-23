set(_machine_sources
    game_module_loader.cpp
    machine.cpp
    overlay_registry.cpp
)

set(_machine_headers
    ../api/runtime/game.h
    ../api/runtime/game_module.h
    game_module_loader.h
    ../api/runtime/images.h
    machine.h
    ../api/runtime/overlay_registry.h
)

add_library(bof3_machine STATIC ${_machine_sources})
target_sources(
    bof3_machine
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_machine_headers}
)
target_link_libraries(
    bof3_machine
    PUBLIC bof3_psx bof3_core
    PRIVATE bof3_warnings
)
target_include_directories(bof3_machine PUBLIC "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
if(CMAKE_BUILD_TYPE STREQUAL "Release")
    # Release gives bof3_core -O3 via bof3_enable_hot_opt; bof3_machine anchors -O2 non-__psyz targets.
    bof3_enable_stl_pch(bof3_machine)
else()
    bof3_reuse_pch(bof3_core bof3_machine)
endif()
bof3_enable_release_lto(bof3_machine)
