if(
    CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
    OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
)
    set(_classic_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend,bof3_frontend>")
else()
    set(_classic_psx_link bof3_psx bof3_psx_backend bof3_frontend)
endif()

add_library(bof3_classic_config STATIC config.cpp)
target_sources(
    bof3_classic_config
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES config.h
)
target_compile_definitions(bof3_classic_config PRIVATE BOF3_VERSION="${PROJECT_VERSION}-rc.2")
target_link_libraries(
    bof3_classic_config
    PUBLIC bof3_core
    PRIVATE ${_classic_psx_link} bof3_warnings
)
target_include_directories(bof3_classic_config PUBLIC "${PROJECT_SOURCE_DIR}/src")

add_executable(bof3-classic main.cpp)
target_link_libraries(
    bof3-classic
    PRIVATE
        bof3_classic_config
        bof3_game
        bof3_code
        bof3_machine
        bof3_frontend
        ${_classic_psx_link}
        bof3_warnings
)

set(_classic_link_args "")
if(NOT MSVC AND NOT APPLE)
    list(APPEND _classic_link_args -static-libstdc++ -static-libgcc $<$<BOOL:${MINGW}>:-static>)
endif()
target_link_options(bof3-classic PRIVATE ${_classic_link_args})

if(BUILD_TESTING)
    add_executable(classic_test "${PROJECT_SOURCE_DIR}/tests/classic_test.cpp")
    target_link_libraries(classic_test PRIVATE bof3_classic_config ${_classic_psx_link} bof3_warnings)
    target_link_options(classic_test PRIVATE ${_classic_link_args})
    add_test(NAME classic_test COMMAND classic_test)
    add_test(NAME classic_software COMMAND classic_test --software)
    set_tests_properties(classic_software PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;BOF3_RENDERER=software"
    )
    add_test(NAME classic_fallback COMMAND classic_test --software)
    set_tests_properties(classic_fallback PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_GPU_DRIVER=unavailable;BOF3_RENDERER=auto"
    )
    add_test(NAME classic_version COMMAND bof3-classic --version)
    add_test(NAME classic_help COMMAND bof3-classic --help)
    set_tests_properties(classic_test classic_version classic_help PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endif()
