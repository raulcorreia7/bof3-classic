cmake_minimum_required(VERSION 3.28)
project(bof3-classic VERSION 0.4.10 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(BOF3_ANDROID_APP "Build the shared library for the Android SDL activity" OFF)
if(BOF3_ANDROID_APP AND NOT ANDROID)
    message(FATAL_ERROR "BOF3_ANDROID_APP requires the Android NDK toolchain")
endif()
if(BOF3_ANDROID_APP)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
endif()

include(cmake/BuildInfo.cmake)
include(cmake/Toolchain.cmake)
bof3_resolve_build_info()
include(CTest)
include(cmake/SharedFormats.cmake)
bof3_use_shared_formats()
find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" -c "import yaml"
    RESULT_VARIABLE _python_yaml_rc
    OUTPUT_QUIET ERROR_QUIET
)
if(NOT _python_yaml_rc EQUAL 0)
    foreach(_py_candidate IN ITEMS
            "${CMAKE_CURRENT_SOURCE_DIR}/../decomp/.venv/bin/python"
            "/usr/bin/python3"
            "/usr/local/bin/python3")
        if(EXISTS "${_py_candidate}")
            execute_process(
                COMMAND "${_py_candidate}" -c "import sys, yaml; assert sys.version_info >= (3, 12)"
                RESULT_VARIABLE _cand_rc
                OUTPUT_QUIET ERROR_QUIET
            )
            if(_cand_rc EQUAL 0)
                # Update both the normal variable set by find_package and the cache entry.
                set(Python3_EXECUTABLE "${_py_candidate}")
                set(Python3_EXECUTABLE "${_py_candidate}" CACHE FILEPATH "Python 3.12+ with PyYAML" FORCE)
                set(_python_yaml_rc 0)
                break()
            endif()
        endif()
    endforeach()
endif()
if(NOT _python_yaml_rc EQUAL 0)
    message(FATAL_ERROR "Python 3.12+ with PyYAML is required (${Python3_EXECUTABLE} lacks 'yaml').")
endif()

# Sources are pinned submodules in third_party (minicoro is vendored); configuring downloads nothing.
# FETCHCONTENT_SOURCE_DIR_<NAME> points at another source tree.
function(classic_source name dir marker)
    string(TOUPPER "${name}" upper)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${dir}")
    if(FETCHCONTENT_SOURCE_DIR_${upper})
        set(source "${FETCHCONTENT_SOURCE_DIR_${upper}}")
    endif()
    if(NOT EXISTS "${source}/${marker}")
        message(FATAL_ERROR "${source}/${marker} is missing. Run 'git submodule update --init' "
            "or set FETCHCONTENT_SOURCE_DIR_${upper}.")
    endif()
    set(${name}_SOURCE_DIR "${source}" PARENT_SCOPE)
endfunction()

if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_DECOMP
        AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bof3-decomp/cmake/native.cmake"
        AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../decomp/cmake/native.cmake")
    get_filename_component(_classic_local_decomp "${CMAKE_CURRENT_SOURCE_DIR}/../decomp" ABSOLUTE)
    set(FETCHCONTENT_SOURCE_DIR_DECOMP "${_classic_local_decomp}" CACHE PATH "Local sibling bof3-decomp checkout")
endif()
classic_source(psyz psyz psyz/src/platform/psyz.c)
classic_source(minicoro minicoro minicoro.h)
classic_source(decomp bof3-decomp cmake/native.cmake)
classic_source(sdl SDL CMakeLists.txt)

set(SDL_STATIC ON CACHE BOOL "" FORCE)
foreach(
    _sdl_off
    IN
    ITEMS
        SDL_SHARED
        SDL_TEST_LIBRARY
        SDL_TESTS
        SDL_EXAMPLES
        SDL_INSTALL
        SDL_CAMERA
        SDL_SENSOR
        SDL_TRAY
        SDL_POWER
        SDL_HAPTIC
        SDL_KMSDRM
        SDL_OPENGL
        SDL_OPENGLES
        SDL_RENDER_GPU
        SDL_RENDER_VULKAN
        SDL_DISKAUDIO
        SDL_FRIBIDI
        SDL_LIBTHAI
)
    set(${_sdl_off} OFF CACHE BOOL "" FORCE)
endforeach()
if(BOF3_ANDROID_APP)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_OPENGLES ON CACHE BOOL "" FORCE)
endif()
add_subdirectory("${sdl_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/sdl" SYSTEM EXCLUDE_FROM_ALL)
foreach(_sdl_target IN ITEMS SDL3-static SDL3-shared SDL3_test SDL_uclibc)
    bof3_disable_ipo(${_sdl_target})
endforeach()

add_library(bof3_minicoro INTERFACE)
target_include_directories(
    bof3_minicoro
    SYSTEM
    INTERFACE "${minicoro_SOURCE_DIR}"
)

add_subdirectory(third_party)

add_subdirectory(src/base)
add_subdirectory(src/console)
add_subdirectory(src/runtime)
add_subdirectory(src/platform)
add_subdirectory(src/app/classic)
add_subdirectory(src/game)

foreach(_hot_target IN ITEMS bof3_core bof3_psx bof3_host psyz)
    bof3_enable_hot_opt(${_hot_target})
endforeach()

install(TARGETS bof3-classic RUNTIME DESTINATION . LIBRARY DESTINATION .)
if(TARGET bof3_game_module)
    install(TARGETS bof3_game_module RUNTIME DESTINATION . LIBRARY DESTINATION .)
endif()
install(FILES README.md CHANGELOG.md LICENSE NOTICE NOTICE-game DESTINATION .)
