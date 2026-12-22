# Cross-platform build prerequisite check invoked via:
#   cmake -DBOF3_DECOMP_DIR=<path> -P tools/doctor.cmake

if(NOT DEFINED BOF3_DECOMP_DIR OR BOF3_DECOMP_DIR STREQUAL "")
    set(BOF3_DECOMP_DIR "third_party/bof3-decomp")
endif()

set(_status 0)

function(_doctor_ok label)
    message("  ok       ${label}")
endfunction()

function(_doctor_optional label note)
    message("  optional ${label}: ${note}")
endfunction()

function(_doctor_missing label hint)
    message("  MISSING  ${label}: ${hint}")
    set(_status 1 PARENT_SCOPE)
endfunction()

cmake_host_system_information(RESULT _host_arch QUERY OS_PLATFORM)
message("Host:")
message("  system   ${CMAKE_HOST_SYSTEM_NAME} (${_host_arch})")

message("Host tools:")
foreach(_tool cmake ninja git)
    find_program(_found_${_tool} NAMES "${_tool}")
    if(_found_${_tool})
        _doctor_ok("${_tool} (${_found_${_tool}})")
    else()
        _doctor_missing("${_tool}" "install it with your package manager")
    endif()
endforeach()

find_program(_python NAMES python3 python)
set(_python_yaml_ok FALSE)
if(_python)
    _doctor_ok("python (${_python})")
    execute_process(
        COMMAND "${_python}" -c "import sys, yaml; assert sys.version_info >= (3, 12)"
        RESULT_VARIABLE _yaml_rc
        OUTPUT_QUIET ERROR_QUIET
    )
    if(_yaml_rc EQUAL 0)
        set(_python_yaml_ok TRUE)
        _doctor_ok("PyYAML (${_python})")
    else()
        # Match CMakeLists.txt fallback candidates when the default python lacks PyYAML.
        foreach(_py_candidate IN ITEMS
                "${CMAKE_CURRENT_LIST_DIR}/../../decomp/.venv/bin/python"
                "/usr/bin/python3"
                "/usr/local/bin/python3")
            if(EXISTS "${_py_candidate}")
                execute_process(
                    COMMAND "${_py_candidate}" -c "import sys, yaml; assert sys.version_info >= (3, 12)"
                    RESULT_VARIABLE _cand_rc
                    OUTPUT_QUIET ERROR_QUIET
                )
                if(_cand_rc EQUAL 0)
                    set(_python_yaml_ok TRUE)
                    _doctor_ok("PyYAML fallback (${_py_candidate})")
                    break()
                endif()
            endif()
        endforeach()
    endif()
    if(NOT _python_yaml_ok)
        _doctor_missing("PyYAML" "install python3-yaml / pyyaml (Python 3.12+) for ${_python}")
    endif()
else()
    _doctor_missing("python" "install Python 3.12 or newer with PyYAML")
endif()

find_program(_cxx NAMES c++ g++ clang++ cl)
if(_cxx)
    _doctor_ok("C++ compiler (${_cxx})")
else()
    _doctor_missing("C++ compiler" "install GCC, Clang, or MSVC with C++23 support")
endif()

message("Optional tools:")
find_program(_glslang NAMES glslangValidator)
if(_glslang)
    _doctor_ok("glslangValidator (${_glslang})")
else()
    _doctor_optional("glslangValidator" "checked-in precompiled shaders are used when absent")
endif()

find_program(_clang_format NAMES clang-format)
if(_clang_format)
    _doctor_ok("clang-format (${_clang_format})")
else()
    _doctor_optional("clang-format" "make format falls back to uvx when available")
endif()

find_program(_clang_tidy NAMES clang-tidy)
if(_clang_tidy)
    _doctor_ok("clang-tidy (${_clang_tidy})")
else()
    _doctor_optional("clang-tidy" "needed only for make lint")
endif()

message("Sources:")
if(EXISTS "third_party/psyz/psyz/CMakeLists.txt" AND EXISTS "third_party/SDL/CMakeLists.txt")
    _doctor_ok("submodules (psyz, SDL)")
else()
    _doctor_missing("submodules" "run make setup (or git submodule update --init)")
endif()

if(EXISTS "${BOF3_DECOMP_DIR}/cmake/native.cmake")
    _doctor_ok("decomp at ${BOF3_DECOMP_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../decomp/cmake/native.cmake")
    _doctor_ok("decomp fallback at ../decomp")
else()
    _doctor_missing(
        "decomp"
        "run make setup or set BOF3_DECOMP_DIR to a bof3-decomp checkout holding cmake/native.cmake"
    )
endif()

message("Disc:")
if(DEFINED ENV{BOF3_DISC} AND NOT "$ENV{BOF3_DISC}" STREQUAL "" AND EXISTS "$ENV{BOF3_DISC}")
    _doctor_ok("BOF3_DISC=$ENV{BOF3_DISC}")
else()
    _doctor_optional("BOF3_DISC" "set to your Breath of Fire III (USA) .cue when running the game")
endif()

if(NOT _status EQUAL 0)
    message(FATAL_ERROR "One or more required prerequisites are missing.")
endif()
