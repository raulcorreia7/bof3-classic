cmake_minimum_required(VERSION 3.28)
project(bof3-classic VERSION 0.1.1 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

include(cmake/Toolchain.cmake)
include(CTest)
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

include(FetchContent)
# Only SDL uses its upstream CMake project directly. The other targets use our build settings.
FetchContent_Declare(psyz
    GIT_REPOSITORY https://github.com/Xeeynamo/psyz.git
    GIT_TAG 00fb42e6f49c146ad760a1f605b15d2a4ec598f0
    GIT_SUBMODULES "" SOURCE_SUBDIR no-auto-build
)
FetchContent_Declare(minicoro
    GIT_REPOSITORY https://github.com/edubart/minicoro.git
    GIT_TAG 02dad0f8b7cbb12fe6e216ae7a76db15ca55cd7b
    GIT_SUBMODULES "" SOURCE_SUBDIR no-auto-build
)
if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_DECOMP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../decomp/cmake/native.cmake")
    get_filename_component(_classic_local_decomp "${CMAKE_CURRENT_SOURCE_DIR}/../decomp" ABSOLUTE)
    set(FETCHCONTENT_SOURCE_DIR_DECOMP "${_classic_local_decomp}" CACHE PATH "Local sibling bof3-decomp checkout")
endif()
FetchContent_Declare(decomp
    GIT_REPOSITORY https://github.com/raulcorreia7/bof3-decomp.git
    GIT_TAG 7ad3fbd9c053acf79f1e66224b16afb75ae4db5b
    GIT_SUBMODULES "" SOURCE_SUBDIR no-auto-build
)
FetchContent_Declare(sdl
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG 4efb4a0d95e8187a77f2574d197e6843e483c5bf
    GIT_SUBMODULES "" SYSTEM EXCLUDE_FROM_ALL
)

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
        SDL_LOCALE
        SDL_HAPTIC
        SDL_OPENGL
        SDL_OPENGLES
        SDL_KMSDRM
        SDL_RENDER_GPU
        SDL_RENDER_VULKAN
        SDL_DISKAUDIO
        SDL_FRIBIDI
        SDL_LIBTHAI
)
    set(${_sdl_off} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_MakeAvailable(psyz minicoro decomp sdl)

add_library(bof3_minicoro INTERFACE)
target_include_directories(
    bof3_minicoro
    SYSTEM
    INTERFACE "${minicoro_SOURCE_DIR}"
)

add_subdirectory(third_party)

set(BOF3_HAS_SDL TRUE)
add_subdirectory(src/platform)
add_subdirectory(src/core)
add_subdirectory(src/psx)
add_subdirectory(src/machine)
add_subdirectory(src/host)
add_subdirectory(src/classic)
add_subdirectory(src/game)

foreach(_hot_target IN ITEMS bof3_core bof3_psx bof3_host psyz)
    bof3_enable_hot_opt(${_hot_target})
endforeach()

install(TARGETS bof3-classic bof3_game_module RUNTIME DESTINATION . LIBRARY DESTINATION .)
install(FILES README.md CHANGELOG.md NOTICE NOTICE-game DESTINATION .)
