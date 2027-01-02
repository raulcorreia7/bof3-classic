bof3_rescan_group(_classic_psx_link bof3_psx bof3_psx_backend)

add_library(bof3_classic_config STATIC config.cpp)
bof3_add_build_info_header(bof3_classic_config)
target_sources(
    bof3_classic_config
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES config.h pacer.h
)
set_source_files_properties(
    config.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "BOF3_VERSION=\"${PROJECT_VERSION}\";BOF3_BUILD_TYPE=\"${BOF3_BUILD_TYPE_EXPR}\";BOF3_COMPILER=\"${BOF3_COMPILER_STRING}\";BOF3_BUILD_TARGET=\"${BOF3_BUILD_TARGET}\""
)
target_link_libraries(
    bof3_classic_config
    PUBLIC bof3_core bof3_raster bof3_machine
    PRIVATE bof3_warnings
)
target_include_directories(bof3_classic_config PUBLIC "${PROJECT_SOURCE_DIR}/src")
bof3_enable_stl_pch(bof3_classic_config)
bof3_enable_release_lto(bof3_classic_config)

if(BOF3_PLATFORM_SDL)
    if(BOF3_ANDROID_APP)
        add_library(
            bof3-classic
            SHARED
            main.cpp
            "${PROJECT_SOURCE_DIR}/src/platform/android/jni_disc_bridge.cpp"
        )
        target_compile_definitions(bof3-classic PRIVATE BOF3_ANDROID_APP=1)
        target_link_libraries(bof3-classic PRIVATE bof3_android_disc)
        target_link_options(bof3-classic PRIVATE -Wl,-z,max-page-size=16384)
    else()
        add_executable(bof3-classic main.cpp)
        if(NOT BOF3_STATIC_GAME_MODULE)
            foreach(_export_target bof3_core bof3_machine bof3_psx psyz)
                if(TARGET ${_export_target})
                    set_target_properties(${_export_target} PROPERTIES BOF3_EXPORT_SYMBOLS ON)
                endif()
            endforeach()
            set_target_properties(
                bof3-classic
                PROPERTIES
                    ENABLE_EXPORTS ON
                    WINDOWS_EXPORT_ALL_SYMBOLS ON
            )
            if(MSVC)
                # Automatic exports scan object files, not members of linked archives.
                foreach(runtime IN ITEMS bof3_machine bof3_psx bof3_core psyz)
                    target_sources(bof3-classic PRIVATE "$<TARGET_OBJECTS:${runtime}>")
                endforeach()
                target_link_options(bof3-classic PRIVATE "/EXPORT:SsFCALL,DATA")
            else()
                set_property(TARGET bof3-classic PROPERTY LINK_LIBRARY_OVERRIDE "WHOLE_ARCHIVE,bof3_machine,bof3_psx,bof3_core,psyz")
                if(APPLE)
                    target_link_options(bof3-classic PRIVATE -Wl,-u,_SsFCALL -Wl,-export_dynamic)
                endif()
            endif()
        endif()
    endif()
    bof3_enable_release_lto(bof3-classic)
    target_compile_definitions(bof3-classic PRIVATE BOF3_VERSION="${PROJECT_VERSION}")
    if(BOF3_STATIC_GAME_MODULE)
        target_compile_definitions(bof3-classic PRIVATE BOF3_STATIC_GAME_MODULE=1)
    endif()
    target_link_libraries(
        bof3-classic
        PRIVATE
            bof3_classic_config
            bof3_sdl_platform
            bof3_sdl_video
            bof3_raster
            bof3_machine
            ${_classic_psx_link}
            bof3_warnings
    )
    bof3_reuse_pch(bof3_classic_config bof3-classic)
    bof3_apply_runtime_link_options(bof3-classic)
    if(MINGW AND NOT BOF3_STATIC_GAME_MODULE)
        # LTO objects hide symbols from the .def generator, so no import library is written without this.
        target_link_options(bof3-classic PRIVATE -Wl,--export-all-symbols)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(classic_test "${PROJECT_SOURCE_DIR}/tests/app/classic_test.cpp")
    bof3_disable_ipo(classic_test)
    set_target_properties(classic_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    if(BOF3_PLATFORM_SDL)
        target_link_libraries(classic_test PRIVATE bof3_classic_config bof3_sdl_platform SDL3::SDL3 ${_classic_psx_link} bof3_warnings)
        target_compile_definitions(classic_test PRIVATE BOF3_PLATFORM_SDL=1)
    else()
        target_link_libraries(classic_test PRIVATE bof3_classic_config ${_classic_psx_link} bof3_warnings)
    endif()
    bof3_apply_runtime_link_options(classic_test)
    bof3_reuse_pch(bof3_classic_config classic_test)
    add_test(NAME classic_test COMMAND classic_test)
    if(BOF3_PLATFORM_SDL)
        add_test(NAME classic_software COMMAND classic_test --software)
        set_tests_properties(classic_software PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;BOF3_RENDERER=software"
        )
        add_test(NAME classic_fallback COMMAND classic_test --fallback)
        set_tests_properties(classic_fallback PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_GPU_DRIVER=unavailable;BOF3_RENDERER=auto"
        )
        set_tests_properties(classic_test PROPERTIES
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
        )
        if(MINGW_WINE_EXECUTABLE)
            # Wine reserves SDL_* for its own drivers. WINESDL_* reaches the guest.
            set_property(TEST classic_test classic_software classic_fallback APPEND
                PROPERTY ENVIRONMENT "WINESDL_AUDIO_DRIVER=dummy")
            set_property(TEST classic_test APPEND PROPERTY ENVIRONMENT "WINESDL_VIDEO_DRIVER=offscreen")
            set_property(TEST classic_software classic_fallback APPEND PROPERTY ENVIRONMENT "WINESDL_VIDEO_DRIVER=dummy")
            set_property(TEST classic_fallback APPEND PROPERTY ENVIRONMENT "WINESDL_GPU_DRIVER=unavailable")
        endif()
    endif()

    if(NOT BOF3_STATIC_GAME_MODULE)
        add_library(classic_valid_module SHARED "${PROJECT_SOURCE_DIR}/tests/runtime/fixtures/valid_game_module.cpp")
        bof3_disable_ipo(classic_valid_module)
        target_link_libraries(classic_valid_module PRIVATE $<COMPILE_ONLY:bof3_machine> bof3_warnings)
        bof3_apply_runtime_link_options(classic_valid_module)
        set_target_properties(classic_valid_module PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules")

        add_library(classic_bad_abi_module SHARED "${PROJECT_SOURCE_DIR}/tests/runtime/fixtures/bad_abi_game_module.cpp")
        bof3_disable_ipo(classic_bad_abi_module)
        target_link_libraries(classic_bad_abi_module PRIVATE $<COMPILE_ONLY:bof3_machine> bof3_warnings)
        bof3_apply_runtime_link_options(classic_bad_abi_module)
        set_target_properties(classic_bad_abi_module PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules")

        add_library(classic_no_entry_module SHARED "${PROJECT_SOURCE_DIR}/tests/runtime/fixtures/no_entry_game_module.cpp")
        bof3_disable_ipo(classic_no_entry_module)
        target_link_libraries(classic_no_entry_module PRIVATE bof3_warnings)
        bof3_apply_runtime_link_options(classic_no_entry_module)
        set_target_properties(classic_no_entry_module PROPERTIES PREFIX "" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules")

        add_executable(classic_game_module_test "${PROJECT_SOURCE_DIR}/tests/runtime/game_module_test.cpp")
        bof3_disable_ipo(classic_game_module_test)
        set_target_properties(classic_game_module_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
        target_link_libraries(classic_game_module_test PRIVATE bof3_machine ${_classic_psx_link} bof3_warnings)
        bof3_apply_runtime_link_options(classic_game_module_test)
        bof3_reuse_pch(bof3_stl_pch classic_game_module_test)
        add_test(
            NAME classic_game_module_test
            COMMAND
                classic_game_module_test
                "$<TARGET_FILE:classic_valid_module>"
                "$<TARGET_FILE:classic_bad_abi_module>"
                "$<TARGET_FILE:classic_no_entry_module>"
        )
    endif()
endif()
