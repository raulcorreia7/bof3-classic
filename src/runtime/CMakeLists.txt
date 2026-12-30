set(_machine_sources
    machine.cpp
    overlay_registry.cpp
)
if(NOT BOF3_STATIC_GAME_MODULE)
    list(APPEND _machine_sources game_module_loader.cpp)
endif()

set(_machine_headers
    game.h
    game_module.h
    game_module_loader.h
    machine.h
    overlay_registry.h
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
if(UNIX AND NOT BOF3_STATIC_GAME_MODULE)
    target_link_libraries(bof3_machine PRIVATE ${CMAKE_DL_LIBS})
endif()
target_include_directories(bof3_machine PUBLIC "${PROJECT_SOURCE_DIR}/src")
bof3_enable_stl_pch(bof3_machine)
bof3_enable_release_lto(bof3_machine)
