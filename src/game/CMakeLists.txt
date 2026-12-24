add_library(bof3_game STATIC game.cpp emi.cpp)
target_sources(
    bof3_game
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            descriptor.h
            emi.h
            native_runtime.h
    PRIVATE
        FILE_SET internal_headers
        TYPE HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES port.h
)
target_link_libraries(bof3_game PUBLIC bof3_machine PRIVATE bof3_warnings)
bof3_enable_stl_pch(bof3_game)
bof3_enable_release_lto(bof3_game)

set(_prelude "${CMAKE_CURRENT_SOURCE_DIR}/port.h")

if(MSVC)
    set(_native_game_opts "")
else()
    set(_native_game_opts
        -fwrapv
    )
endif()

set(BOF3_DECOMP_NATIVE_PSYQ_TARGET "bof3_psyq_compat" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_PRELUDE "${_prelude}" CACHE FILEPATH "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_DEFS "BOF3_PORT=1" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_OPTIONS "${_native_game_opts}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN OFF CACHE BOOL "" FORCE)
set(BOF3_NATIVE_EMIT_CACHE
    "${PROJECT_SOURCE_DIR}/build/.cache/native-emit"
    CACHE PATH
    "Folder that keeps native.py emit output by input key; empty runs it on every configure")
if(EXISTS "${PROJECT_SOURCE_DIR}/tools/decomp_python.py")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tools/decomp_python.py"
    )
endif()
if(Python3_EXECUTABLE AND BOF3_NATIVE_EMIT_CACHE)
    set(_bof3_launcher_args
        "\"${Python3_EXECUTABLE}\" \"${PROJECT_SOURCE_DIR}/tools/decomp_python.py\" --cache \"${BOF3_NATIVE_EMIT_CACHE}\"")
    if(CMAKE_HOST_WIN32)
        set(_bof3_launcher "${CMAKE_CURRENT_BINARY_DIR}/decomp-python.cmd")
        file(CONFIGURE OUTPUT "${_bof3_launcher}" CONTENT "@${_bof3_launcher_args} %*\r\n" @ONLY)
    else()
        set(_bof3_launcher "${CMAKE_CURRENT_BINARY_DIR}/decomp-python")
        file(CONFIGURE OUTPUT "${_bof3_launcher}" CONTENT "#!/bin/sh\nexec ${_bof3_launcher_args} \"$@\"\n" @ONLY)
        file(
            CHMOD "${_bof3_launcher}"
            PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE
                        WORLD_READ WORLD_EXECUTE
        )
    endif()
    set(BOF3_DECOMP_GENERATOR_PYTHON "${_bof3_launcher}" CACHE FILEPATH "" FORCE)
else()
    set(BOF3_DECOMP_GENERATOR_PYTHON "${Python3_EXECUTABLE}" CACHE FILEPATH "" FORCE)
endif()
set(BOF3_DECOMP_NATIVE_UNBUNDLED_SOURCES
    "emi+etc+game+00/engine+area+map+area_setup_script.c"
    CACHE STRING "" FORCE)
add_subdirectory("${decomp_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/decomp" EXCLUDE_FROM_ALL)

# Decompiled overlay code intentionally copies past a five-byte name row and trips
# GCC 13's array-bounds diagnostic in Release builds; keep the warning, not -Werror.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(native_game PRIVATE -Wno-error=array-bounds)
endif()

# Keep the original interpreter behind the contiguous stream adapter.
set_property(
    SOURCE "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+etc+game+00/engine+area+map+area_setup_script.c"
    TARGET_DIRECTORY native_game
    APPEND PROPERTY COMPILE_DEFINITIONS Area_RunSetupStream=Bof3RunContiguousSetup
)

# Decomp units have cross-TU prototype mismatches (e.g. Actor_RequestRoute) that GCC LTO flags.
set_target_properties(
    native_game
    native_slots
    PROPERTIES
        UNITY_BUILD OFF
)
foreach(_decomp_target IN ITEMS native_game native_slots native native_stub native_game_widescreen)
    bof3_disable_ipo(${_decomp_target})
endforeach()

if(MSVC)
    set(_port_game_c_args
        /J
        ${_native_game_opts}
        -DTARGET_PSX=0
        -DBOF3_PORT=1
        "/FI${_prelude}"
        "-I${decomp_SOURCE_DIR}/src"
        "-I${decomp_SOURCE_DIR}/include"
    )
else()
    set(_port_game_c_args
        -funsigned-char
        ${_native_game_opts}
        -DTARGET_PSX=0
        -DBOF3_PORT=1
        "SHELL:-include \"${_prelude}\""
        "-I${decomp_SOURCE_DIR}/src"
        "-I${decomp_SOURCE_DIR}/include"
    )
endif()

add_library(bof3_native_bindings OBJECT native_bindings.c)
bof3_enable_release_lto(bof3_native_bindings)
set_target_properties(
    bof3_native_bindings
    PROPERTIES
        C_STANDARD 17
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        UNITY_BUILD OFF
)
target_link_libraries(bof3_native_bindings PRIVATE bof3_psyq_compat)
target_compile_options(bof3_native_bindings PRIVATE ${_port_game_c_args})

add_library(bof3_native_runtime OBJECT native_runtime.cpp)
bof3_enable_release_lto(bof3_native_runtime)
target_link_libraries(
    bof3_native_runtime
    PRIVATE
        bof3_game
        native_slots
        bof3_warnings
)
bof3_reuse_pch(bof3_game bof3_native_runtime)

add_library(
    bof3_code
    STATIC
    $<TARGET_OBJECTS:bof3_native_bindings>
    $<TARGET_OBJECTS:bof3_native_runtime>
    $<TARGET_OBJECTS:native_game>
    $<TARGET_OBJECTS:native_slots>
)
set_target_properties(
    bof3_code
    PROPERTIES
        LINKER_LANGUAGE CXX
        POSITION_INDEPENDENT_CODE ON
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
        UNITY_BUILD OFF
)

set_target_properties(
    bof3_game
    bof3_native_bindings
    bof3_native_runtime
    native_game
    native_slots
    PROPERTIES POSITION_INDEPENDENT_CODE ON
)

if(NOT BOF3_ANDROID_APP)
    add_library(bof3_game_module SHARED module_entry.cpp)
    bof3_enable_release_lto(bof3_game_module)
    bof3_serialize_final_link(bof3_game_module)
    set_target_properties(
        bof3_game_module
        PROPERTIES
            OUTPUT_NAME "game"
            PREFIX ""
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    target_compile_definitions(bof3_game_module PRIVATE BOF3_VERSION="${PROJECT_VERSION}")
    bof3_rescan_group(_game_mod_archives $<TARGET_FILE:bof3_game> bof3_code)
    target_link_libraries(
        bof3_game_module
        PRIVATE
            $<COMPILE_ONLY:bof3_game>
            ${_game_mod_archives}
            bof3_warnings
    )
    bof3_reuse_pch(bof3_game bof3_game_module)
    add_dependencies(bof3_game_module bof3_game)

    if(APPLE)
        target_link_options(bof3_game_module PRIVATE -Wl,-undefined,dynamic_lookup)
        add_dependencies(bof3-classic bof3_game_module)
    elseif(WIN32)
        target_link_libraries(bof3_game_module PRIVATE bof3-classic)
    else()
        add_dependencies(bof3-classic bof3_game_module)
    endif()

    if(NOT MSVC AND NOT APPLE)
        set(_game_mod_link_args -static-libstdc++ -static-libgcc)
        if(MINGW)
            list(
                APPEND _game_mod_link_args
                -Wl,--exclude-libs,libwinpthread.a:libpthread.a:libstdc++.a:libgcc.a:libgcc_eh.a
                "SHELL:-Wl,--push-state,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,--pop-state"
            )
        endif()
        target_link_options(bof3_game_module PRIVATE ${_game_mod_link_args})
    endif()
else()
    target_link_libraries(bof3-classic PRIVATE bof3_game bof3_code)
endif()

if(BUILD_TESTING AND NOT BOF3_ANDROID_APP)
    add_test(
        NAME classic_game_module_runtime_test
        COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/runtime/game_module_runtime_test.py"
            --engine "$<TARGET_FILE:bof3-classic>"
            --module "$<TARGET_FILE:bof3_game_module>"
            --bad-abi "$<TARGET_FILE:classic_bad_abi_module>"
    )
    set_tests_properties(
        classic_game_module_runtime_test
        PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endif()
