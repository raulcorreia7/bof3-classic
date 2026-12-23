# Toolchain acceleration (ccache, fast linker, unity build, LTO) and shared compiler warnings.

option(BOF3_CCACHE "Use ccache compiler launcher when available" ON)
option(BOF3_UNITY_BUILD "Enable CMake UNITY_BUILD for faster Release/non-tidy builds" OFF)
option(BOF3_LTO "Enable IPO/LTO for Release builds when supported" ON)
set(BOF3_LTO_JOBS "2" CACHE STRING "Maximum parallel GCC LTO workers for Release links")
set(BOF3_LINK_JOBS "1" CACHE STRING "Maximum concurrent Ninja final link jobs for shipped Release binaries")
option(BOF3_FAST_LINKER "Use mold or lld linker on Linux when available" ON)
option(BOF3_SPLIT_DWARF "Enable -gsplit-dwarf (and zstd debug compression when supported) for fast Debug links" OFF)
set(BOF3_PORT_ARCH "" CACHE STRING "Optional -march=<arch> applied to port targets only (e.g. x86-64-v3)")

set(BOF3_PCH "AUTO" CACHE STRING "Precompiled headers: AUTO, ON, OFF")
set_property(CACHE BOF3_PCH PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${BOF3_PCH}" _bof3_pch_mode)
if(NOT _bof3_pch_mode MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "Invalid BOF3_PCH='${BOF3_PCH}'; expected AUTO, ON, or OFF")
endif()

if(
    BOF3_CCACHE
    AND NOT DEFINED CMAKE_C_COMPILER_LAUNCHER
    AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER
)
    find_program(_bof3_ccache ccache HINTS "$ENV{MSYSTEM_PREFIX}/../mingw64/bin" "C:/msys64/mingw64/bin")
    set(_bof3_launcher_candidate "${_bof3_ccache}")
    if(NOT _bof3_launcher_candidate)
        find_program(_bof3_sccache sccache HINTS "$ENV{MSYSTEM_PREFIX}/../mingw64/bin" "C:/msys64/mingw64/bin")
        set(_bof3_launcher_candidate "${_bof3_sccache}")
    endif()
    if(_bof3_launcher_candidate)
        get_filename_component(_bof3_launcher_name "${_bof3_launcher_candidate}" NAME_WE)
        string(TOLOWER "${_bof3_launcher_name}" _bof3_launcher_name)
        if(_bof3_pch_mode STREQUAL "ON" AND _bof3_launcher_name STREQUAL "ccache")
            set(_bof3_sloppiness "pch_defines,time_macros")
            if(DEFINED ENV{CCACHE_SLOPPINESS} AND NOT "$ENV{CCACHE_SLOPPINESS}" STREQUAL "")
                set(_bof3_sloppiness "$ENV{CCACHE_SLOPPINESS}")
                if(NOT _bof3_sloppiness MATCHES "(^|,)pch_defines(,|$)")
                    string(APPEND _bof3_sloppiness ",pch_defines")
                endif()
                if(NOT _bof3_sloppiness MATCHES "(^|,)time_macros(,|$)")
                    string(APPEND _bof3_sloppiness ",time_macros")
                endif()
            endif()
            set(_bof3_launcher_value
                "${CMAKE_COMMAND};-E;env;CCACHE_SLOPPINESS=${_bof3_sloppiness};${_bof3_launcher_candidate}"
            )
        else()
            set(_bof3_launcher_value "${_bof3_launcher_candidate}")
        endif()
        set(CMAKE_C_COMPILER_LAUNCHER "${_bof3_launcher_value}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_bof3_launcher_value}")
    endif()
endif()
# ccache cannot cache PCH compiles without relaxing #define checks; keep builds cacheable.
if(
    _bof3_pch_mode STREQUAL "OFF"
    OR (
        _bof3_pch_mode STREQUAL "AUTO"
        AND (
            CMAKE_C_COMPILER_LAUNCHER MATCHES "ccache"
            OR CMAKE_CXX_COMPILER_LAUNCHER MATCHES "ccache"
        )
    )
)
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
endif()

set(_bof3_fast_ld_flag "")
if(
    BOF3_FAST_LINKER
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
    AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_SHARED_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_MODULE_LINKER_FLAGS MATCHES "-fuse-ld="
)
    include(CheckLinkerFlag)
    # ld.lld cannot read GCC -fno-fat-lto-objects archives; skip it under GCC Release LTO.
    set(_bof3_ld_candidates "mold:mold")
    if(NOT (BOF3_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release" AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")))
        list(APPEND _bof3_ld_candidates "lld:ld.lld")
    endif()
    foreach(_bof3_ld_candidate IN LISTS _bof3_ld_candidates)
        string(REPLACE ":" ";" _bof3_ld_pair "${_bof3_ld_candidate}")
        list(GET _bof3_ld_pair 0 _bof3_ld_name)
        list(GET _bof3_ld_pair 1 _bof3_ld_bin)
        find_program(_bof3_ld_${_bof3_ld_name} "${_bof3_ld_bin}")
        if(_bof3_ld_${_bof3_ld_name})
            check_linker_flag(CXX "-fuse-ld=${_bof3_ld_name}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                set(_bof3_fast_ld_flag "-fuse-ld=${_bof3_ld_name}")
                add_link_options("${_bof3_fast_ld_flag}")
                message(STATUS "bof3 fast linker: ${_bof3_ld_name}")
                break()
            endif()
        endif()
    endforeach()
endif()

if(
    BOF3_SPLIT_DWARF
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND NOT CMAKE_CROSSCOMPILING
    AND (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-gsplit-dwarf" _bof3_has_split_dwarf)
    if(_bof3_has_split_dwarf)
        add_compile_options($<$<CONFIG:Debug,RelWithDebInfo>:-gsplit-dwarf>)
        check_cxx_compiler_flag("-gz=zstd" _bof3_has_gz_zstd)
        if(_bof3_has_gz_zstd)
            add_compile_options($<$<CONFIG:Debug,RelWithDebInfo>:-gz=zstd>)
        endif()
        if(NOT _bof3_fast_ld_flag STREQUAL "")
            include(CheckLinkerFlag)
            check_linker_flag(CXX "${_bof3_fast_ld_flag};-Wl,--gdb-index" _bof3_has_gdb_index)
            if(_bof3_has_gdb_index)
                add_link_options($<$<CONFIG:Debug,RelWithDebInfo>:-Wl,--gdb-index>)
            endif()
        endif()
    endif()
endif()

if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_JOB_POOLS)
    cmake_host_system_information(RESULT _bof3_cpu_count QUERY NUMBER_OF_LOGICAL_CORES)
    math(EXPR _bof3_link_jobs "${_bof3_cpu_count} / 4")
    if(_bof3_link_jobs LESS 2)
        set(_bof3_link_jobs 2)
    elseif(_bof3_link_jobs GREATER 8)
        set(_bof3_link_jobs 8)
    endif()
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS "link=${_bof3_link_jobs}")
    set(CMAKE_JOB_POOL_LINK link)
endif()

if(
    BOF3_UNITY_BUILD
    AND NOT CMAKE_CXX_CLANG_TIDY
    AND NOT CMAKE_C_CLANG_TIDY
    AND CMAKE_BUILD_TYPE STREQUAL "Release"
)
    set(CMAKE_UNITY_BUILD ON)
endif()

set(_bof3_ipo_enabled FALSE)
if(BOF3_LTO AND NOT MINGW AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _bof3_ipo_supported OUTPUT _bof3_ipo_error)
    if(_bof3_ipo_supported)
        set(_bof3_ipo_enabled TRUE)
    endif()
endif()

# Opt first-party runtime libraries and shipped binaries into Release LTO explicitly; tests,
# fixtures, SDL, psyz and decomp stay non-LTO.
function(bof3_enable_release_lto target)
    if(NOT TARGET "${target}" OR NOT _bof3_ipo_enabled)
        return()
    endif()
    set_target_properties("${target}" PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    if(
        (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        AND NOT BOF3_LTO_JOBS STREQUAL ""
    )
        target_link_options("${target}" PRIVATE $<$<CONFIG:Release>:-flto=${BOF3_LTO_JOBS}>)
    endif()
endfunction()

function(bof3_disable_ipo target)
    if(NOT TARGET "${target}")
        return()
    endif()
    set_target_properties(
        "${target}"
        PROPERTIES
            INTERPROCEDURAL_OPTIMIZATION OFF
            INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
    )
endfunction()

if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MSVC)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MINGW)
        # Release deliverables ship without a symbol table; debug/sanitizer builds keep symbols.
        add_link_options($<$<CONFIG:Release>:-s>)
    elseif(APPLE)
        # macOS release deliverables keep only exported symbols, never local/debug symbols.
        add_link_options($<$<CONFIG:Release>:-Wl,-x>)
    endif()
endif()

set(_bof3_link_pool_enabled FALSE)
if(
    CMAKE_BUILD_TYPE STREQUAL "Release"
    AND CMAKE_GENERATOR MATCHES "Ninja"
    AND NOT BOF3_LINK_JOBS STREQUAL ""
)
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS "bof3_final_link=${BOF3_LINK_JOBS}")
    set(_bof3_link_pool_enabled TRUE)
endif()

# Only the shipped binaries are serialized; archives and non-LTO test links stay parallel.
function(bof3_serialize_final_link target)
    if(NOT TARGET "${target}" OR NOT _bof3_link_pool_enabled)
        return()
    endif()
    set_property(TARGET "${target}" PROPERTY JOB_POOL_LINK bof3_final_link)
endfunction()

add_library(bof3_warnings INTERFACE)
target_compile_features(bof3_warnings INTERFACE cxx_std_23)
if(MSVC)
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:/W4 /WX /permissive->
            $<$<COMPILE_LANGUAGE:CXX>:/EHs-c- /GR->
    )
    target_compile_definitions(
        bof3_warnings
        INTERFACE
            _HAS_EXCEPTIONS=0
            _CRT_SECURE_NO_WARNINGS
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
else()
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough -Wundef -Wframe-larger-than=65536 -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -Wnon-virtual-dtor -Woverloaded-virtual>
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(bof3_warnings INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-Wsign-conversion>)
    endif()
    set(_bof3_port_rel_flags
        -fno-omit-frame-pointer
        -ffunction-sections
        -fdata-sections
        $<IF:$<BOOL:$<TARGET_PROPERTY:BOF3_EXPORT_SYMBOLS>>,-fvisibility=default,-fvisibility=hidden>
    )
    if(NOT BOF3_PORT_ARCH STREQUAL "")
        list(APPEND _bof3_port_rel_flags "-march=${BOF3_PORT_ARCH}")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND _bof3_port_rel_flags -fno-semantic-interposition)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            list(APPEND _bof3_port_rel_flags -fno-plt)
        endif()
    endif()
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:${_bof3_port_rel_flags}>
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:-fvisibility-inlines-hidden>
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        include(CheckLinkerFlag)
        check_linker_flag(CXX "${_bof3_fast_ld_flag};-Wl,--gc-sections" _bof3_ld_gc_ok)
        if(_bof3_ld_gc_ok)
            add_link_options($<$<CONFIG:Release>:-Wl,--gc-sections>)
        endif()
        check_linker_flag(CXX "${_bof3_fast_ld_flag};-Wl,--icf=safe" _bof3_ld_icf_ok)
        if(_bof3_ld_icf_ok)
            add_link_options($<$<CONFIG:Release>:-Wl,--icf=safe>)
        endif()
    endif()
endif()

function(bof3_enable_hot_opt target)
    if(NOT TARGET "${target}" OR MSVC)
        return()
    endif()
    set(_hot_flags -O3)
    if(NOT BOF3_PORT_ARCH STREQUAL "")
        list(APPEND _hot_flags "-march=${BOF3_PORT_ARCH}")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(
            APPEND
            _hot_flags
            -fno-omit-frame-pointer
            -ffunction-sections
            -fdata-sections
            $<IF:$<BOOL:$<TARGET_PROPERTY:BOF3_EXPORT_SYMBOLS>>,-fvisibility=default,-fvisibility=hidden>
            -fno-semantic-interposition
        )
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            list(APPEND _hot_flags -fno-plt)
        endif()
    endif()
    target_compile_options(
        "${target}"
        PRIVATE
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:${_hot_flags}>
    )
endfunction()
