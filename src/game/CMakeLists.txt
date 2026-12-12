add_library(bof3_game STATIC game.cpp emi.cpp)
target_link_libraries(bof3_game PUBLIC bof3_machine PRIVATE bof3_warnings)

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
set(BOF3_DECOMP_GENERATOR_PYTHON "${Python3_EXECUTABLE}" CACHE FILEPATH "" FORCE)
add_subdirectory("${decomp_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/decomp" EXCLUDE_FROM_ALL)

# Decomp units have cross-TU prototype mismatches (e.g. Actor_RequestRoute) that GCC LTO flags.
set_target_properties(
    native_game
    native_slots
    PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
        UNITY_BUILD OFF
)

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
target_link_libraries(
    bof3_native_runtime
    PRIVATE
        bof3_game
        native_slots
        bof3_warnings
)

add_library(bof3_code INTERFACE)
target_sources(
    bof3_code
    INTERFACE
        $<TARGET_OBJECTS:bof3_native_bindings>
        $<TARGET_OBJECTS:bof3_native_runtime>
        $<TARGET_OBJECTS:native_game>
        $<TARGET_OBJECTS:native_slots>
)
