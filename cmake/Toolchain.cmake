# Toolchain acceleration and shared compiler warnings.

set(CMAKE_OPTIMIZE_DEPENDENCIES ON)

option(BOF3_CCACHE "Use ccache compiler launcher when available" ON)
option(BOF3_UNITY_BUILD "Enable CMake UNITY_BUILD for faster clean/Release non-tidy builds" OFF)
option(BOF3_LTO "Enable IPO/LTO for Release builds when supported" ON)
set(BOF3_LTO_JOBS "auto" CACHE STRING "Maximum parallel GCC LTO workers for Release links")
set(BOF3_LINK_JOBS "1" CACHE STRING "Maximum concurrent Ninja final link jobs for shipped Release binaries")
option(BOF3_FAST_LINKER "Use wild, mold, or lld linker on Linux when available" ON)
option(BOF3_GDB_INDEX "Emit .gdb_index under Split DWARF + mold/lld" OFF)
option(BOF3_MSVC_FASTLINK "Use /DEBUG:FASTLINK for Debug builds on MSVC" ON)
option(BOF3_TIME_TRACE "Emit per-TU compile timing traces when supported" OFF)
set(BOF3_PORT_ARCH "" CACHE STRING "Optional -march=<arch> applied to port targets only (e.g. x86-64-v3)")

set(BOF3_PCH "AUTO" CACHE STRING "Precompiled headers: AUTO, ON, OFF")
set_property(CACHE BOF3_PCH PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${BOF3_PCH}" _bof3_pch_mode)
if(NOT _bof3_pch_mode MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "Invalid BOF3_PCH='${BOF3_PCH}'; expected AUTO, ON, or OFF")
endif()

set(BOF3_SPLIT_DWARF "AUTO" CACHE STRING "Split DWARF for Linux Debug builds: AUTO, ON, OFF")
set_property(CACHE BOF3_SPLIT_DWARF PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${BOF3_SPLIT_DWARF}" _bof3_split_dwarf_mode)
if(NOT _bof3_split_dwarf_mode MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "Invalid BOF3_SPLIT_DWARF='${BOF3_SPLIT_DWARF}'; expected AUTO, ON, or OFF")
endif()

set(BOF3_THIN_ARCHIVES "AUTO" CACHE STRING "Thin static archives for Linux Debug builds: AUTO, ON, OFF")
set_property(CACHE BOF3_THIN_ARCHIVES PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${BOF3_THIN_ARCHIVES}" _bof3_thin_archives_mode)
if(NOT _bof3_thin_archives_mode MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "Invalid BOF3_THIN_ARCHIVES='${BOF3_THIN_ARCHIVES}'; expected AUTO, ON, or OFF")
endif()

if(BOF3_TIME_TRACE)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-ftime-trace" _bof3_has_ftime_trace)
    if(_bof3_has_ftime_trace)
        add_compile_options(-ftime-trace)
        message(STATUS "bof3 time trace: -ftime-trace")
    else()
        check_cxx_compiler_flag("-ftime-report" _bof3_has_ftime_report)
        if(_bof3_has_ftime_report)
            add_compile_options(-ftime-report)
            message(STATUS "bof3 time trace: -ftime-report")
        endif()
    endif()
endif()

if(
    BOF3_CCACHE
    AND NOT BOF3_TIME_TRACE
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
        if(NOT _bof3_pch_mode STREQUAL "OFF" AND _bof3_launcher_name STREQUAL "ccache")
            set(_bof3_sloppiness_present TRUE)
            set(_bof3_sloppiness "pch_defines,time_macros,include_file_ctime,include_file_mtime")
            if(DEFINED ENV{CCACHE_SLOPPINESS} AND NOT "$ENV{CCACHE_SLOPPINESS}" STREQUAL "")
                set(_bof3_sloppiness "$ENV{CCACHE_SLOPPINESS}")
                foreach(
                    _bof3_req_slop
                    IN
                    ITEMS pch_defines time_macros include_file_ctime include_file_mtime
                )
                    if(NOT _bof3_sloppiness MATCHES "(^|,)${_bof3_req_slop}(,|$)")
                        set(_bof3_sloppiness_present FALSE)
                        string(APPEND _bof3_sloppiness ",${_bof3_req_slop}")
                    endif()
                endforeach()
            else()
                set(_bof3_sloppiness_present FALSE)
            endif()
            if(_bof3_sloppiness_present)
                set(_bof3_cxx_launcher_value "${_bof3_launcher_candidate}")
            else()
                set(_bof3_cxx_launcher_value
                    "${CMAKE_COMMAND};-E;env;CCACHE_SLOPPINESS=${_bof3_sloppiness};${_bof3_launcher_candidate}"
                )
            endif()
        else()
            set(_bof3_cxx_launcher_value "${_bof3_launcher_candidate}")
        endif()
        set(CMAKE_C_COMPILER_LAUNCHER "${_bof3_launcher_candidate}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_bof3_cxx_launcher_value}")
    endif()
endif()
if(_bof3_pch_mode STREQUAL "OFF")
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
elseif(_bof3_pch_mode STREQUAL "AUTO")
    set(_launcher_exe "")
    if(CMAKE_CXX_COMPILER_LAUNCHER)
        list(GET CMAKE_CXX_COMPILER_LAUNCHER 0 _launcher_exe)
    elseif(CMAKE_C_COMPILER_LAUNCHER)
        list(GET CMAKE_C_COMPILER_LAUNCHER 0 _launcher_exe)
    endif()
    if(_launcher_exe MATCHES "sccache")
        set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
    endif()
endif()
if(NOT CMAKE_DISABLE_PRECOMPILE_HEADERS)
    set(CMAKE_PCH_INSTANTIATE_TEMPLATES ON)
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options(
            $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:GNU>>:-fpch-preprocess>
            $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU>>:-fpch-preprocess>
        )
    endif()
endif()

# Shared C++ PCH helpers; targets reusing an anchor must match -D, -fPIC, and Release -O flags.
function(bof3_enable_pch target)
    if(NOT TARGET "${target}" OR CMAKE_DISABLE_PRECOMPILE_HEADERS OR CMAKE_CXX_CLANG_TIDY)
        return()
    endif()
    set(_bof3_pch_headers "")
    foreach(_hdr IN LISTS ARGN)
        list(APPEND _bof3_pch_headers "$<$<COMPILE_LANGUAGE:CXX>:${_hdr}>")
    endforeach()
    target_precompile_headers("${target}" PRIVATE ${_bof3_pch_headers})
endfunction()

function(bof3_enable_stl_pch target)
    bof3_enable_pch(
        "${target}"
        <algorithm>
        <array>
        <cstddef>
        <cstdint>
        <filesystem>
        <format>
        <optional>
        <span>
        <string>
        <string_view>
        <vector>
        ${ARGN}
    )
endfunction()

function(bof3_reuse_pch anchor)
    if(NOT TARGET "${anchor}" OR CMAKE_DISABLE_PRECOMPILE_HEADERS OR CMAKE_CXX_CLANG_TIDY)
        return()
    endif()
    foreach(_t IN LISTS ARGN)
        if(TARGET "${_t}")
            if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                bof3_enable_stl_pch("${_t}")
            else()
                target_precompile_headers("${_t}" REUSE_FROM "${anchor}")
            endif()
        endif()
    endforeach()
endfunction()

function(bof3_rescan_group out_var)
    if(COMMAND format_rescan_group)
        format_rescan_group(_bof3_rescan_out ${ARGN})
        set("${out_var}" "${_bof3_rescan_out}" PARENT_SCOPE)
        return()
    endif()
    if(
        CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
        OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
    )
        list(JOIN ARGN "," _bof3_rescan_list)
        set("${out_var}" "$<LINK_GROUP:RESCAN,${_bof3_rescan_list}>" PARENT_SCOPE)
    else()
        set("${out_var}" "${ARGN}" PARENT_SCOPE)
    endif()
endfunction()

function(bof3_add_pch_anchor anchor)
    if(CMAKE_DISABLE_PRECOMPILE_HEADERS OR CMAKE_CXX_CLANG_TIDY)
        return()
    endif()
    cmake_parse_arguments(
        ARG
        "NO_WARNINGS"
        ""
        "LIBS;COMPILE_OPTIONS;EXTRA_HEADERS"
        ${ARGN}
    )
    set(_stub "${CMAKE_CURRENT_BINARY_DIR}/${anchor}_stub.cpp")
    file(CONFIGURE OUTPUT "${_stub}" CONTENT "// Empty stub for shared PCH anchor.\n")
    add_library("${anchor}" OBJECT EXCLUDE_FROM_ALL "${_stub}")
    set_target_properties(
        "${anchor}"
        PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
            UNITY_BUILD OFF
    )
    set(_libs ${ARG_LIBS})
    if(NOT ARG_NO_WARNINGS AND TARGET bof3_warnings)
        list(APPEND _libs bof3_warnings)
    endif()
    if(_libs)
        target_link_libraries("${anchor}" PRIVATE ${_libs})
    endif()
    if(ARG_COMPILE_OPTIONS)
        target_compile_options("${anchor}" PRIVATE ${ARG_COMPILE_OPTIONS})
    endif()
    bof3_enable_stl_pch("${anchor}" ${ARG_EXTRA_HEADERS})
endfunction()

set(_bof3_fast_ld_flag "")
set(_bof3_fast_ld_name "")
set(_bof3_is_release_lto FALSE)
if(BOF3_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
    set(_bof3_is_release_lto TRUE)
endif()
if(DEFINED CMAKE_LINKER_TYPE AND NOT "${CMAKE_LINKER_TYPE}" STREQUAL "")
    string(TOLOWER "${CMAKE_LINKER_TYPE}" _bof3_fast_ld_name)
    if(DEFINED CMAKE_CXX_USING_LINKER_${CMAKE_LINKER_TYPE})
        set(_bof3_fast_ld_flag "${CMAKE_CXX_USING_LINKER_${CMAKE_LINKER_TYPE}}")
    endif()
elseif(
    BOF3_FAST_LINKER
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND NOT CMAKE_CROSSCOMPILING
    AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
    AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-fuse-ld=|--ld-path="
    AND NOT CMAKE_SHARED_LINKER_FLAGS MATCHES "-fuse-ld=|--ld-path="
    AND NOT CMAKE_MODULE_LINKER_FLAGS MATCHES "-fuse-ld=|--ld-path="
)
    include(CheckLinkerFlag)
    if(_bof3_is_release_lto)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            # Prefer lld for Clang ThinLTO + incremental ThinLTO cache.
            set(_bof3_ld_candidates "LLD:lld:ld.lld" "MOLD:mold:mold")
        else()
            # ld.lld/wild cannot read GCC -fno-fat-lto-objects archives; use mold under GCC Release LTO.
            set(_bof3_ld_candidates "MOLD:mold:mold")
        endif()
    else()
        set(_bof3_ld_candidates "WILD:wild:wild" "MOLD:mold:mold" "LLD:lld:ld.lld")
    endif()
    foreach(_bof3_ld_candidate IN LISTS _bof3_ld_candidates)
        string(REPLACE ":" ";" _bof3_ld_pair "${_bof3_ld_candidate}")
        list(GET _bof3_ld_pair 0 _bof3_ld_type)
        list(GET _bof3_ld_pair 1 _bof3_ld_name)
        list(GET _bof3_ld_pair 2 _bof3_ld_bin)
        find_program(_bof3_ld_${_bof3_ld_name} "${_bof3_ld_bin}")
        if(NOT _bof3_ld_${_bof3_ld_name})
            continue()
        endif()
        if(DEFINED CMAKE_CXX_USING_LINKER_${_bof3_ld_type})
            set(_bof3_cand_flag "${CMAKE_CXX_USING_LINKER_${_bof3_ld_type}}")
            check_linker_flag(CXX "${_bof3_cand_flag}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                set(CMAKE_LINKER_TYPE "${_bof3_ld_type}")
                set(_bof3_fast_ld_flag "${_bof3_cand_flag}")
                set(_bof3_fast_ld_name "${_bof3_ld_name}")
                message(STATUS "bof3 fast linker: ${_bof3_ld_name} (CMAKE_LINKER_TYPE=${_bof3_ld_type})")
                break()
            endif()
        else()
            check_linker_flag(CXX "-fuse-ld=${_bof3_ld_name}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                set(_bof3_fast_ld_flag "-fuse-ld=${_bof3_ld_name}")
                set(_bof3_fast_ld_name "${_bof3_ld_name}")
                add_link_options("${_bof3_fast_ld_flag}")
                message(STATUS "bof3 fast linker: ${_bof3_ld_name}")
                break()
            elseif(_bof3_ld_name STREQUAL "wild" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                check_linker_flag(CXX "--ld-path=wild" _bof3_ld_wild_path_ok)
                if(_bof3_ld_wild_path_ok)
                    set(_bof3_fast_ld_flag "--ld-path=wild")
                    set(_bof3_fast_ld_name "wild")
                    add_link_options("${_bof3_fast_ld_flag}")
                    message(STATUS "bof3 fast linker: wild (--ld-path=wild)")
                    break()
                endif()
            endif()
        endif()
    endforeach()
endif()
set(_bof3_probe_ld_prefix "")
if(NOT DEFINED CMAKE_LINKER_TYPE AND NOT _bof3_fast_ld_flag STREQUAL "")
    set(_bof3_probe_ld_prefix "${_bof3_fast_ld_flag};")
endif()

set(_bof3_use_split_dwarf FALSE)
if(_bof3_split_dwarf_mode STREQUAL "ON")
    set(_bof3_use_split_dwarf TRUE)
elseif(_bof3_split_dwarf_mode STREQUAL "AUTO" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_bof3_use_split_dwarf TRUE)
endif()
if(
    _bof3_use_split_dwarf
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND NOT CMAKE_CROSSCOMPILING
    AND (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-gsplit-dwarf" _bof3_has_split_dwarf)
    if(_bof3_has_split_dwarf)
        add_compile_options($<$<CONFIG:Debug>:-gsplit-dwarf>)
        check_cxx_compiler_flag("-gz=zstd" _bof3_has_gz_zstd)
        if(_bof3_has_gz_zstd)
            add_compile_options($<$<CONFIG:Debug>:-gz=zstd>)
        endif()
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            check_cxx_compiler_flag("-gsimple-template-names" _bof3_has_simple_templates)
            if(_bof3_has_simple_templates)
                add_compile_options($<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:CXX>>:-gsimple-template-names>)
            endif()
        endif()
        if(
            BOF3_GDB_INDEX
            AND NOT _bof3_fast_ld_flag STREQUAL ""
            AND NOT _bof3_fast_ld_name STREQUAL "wild"
        )
            include(CheckLinkerFlag)
            check_linker_flag(CXX "${_bof3_probe_ld_prefix}LINKER:--gdb-index" _bof3_has_gdb_index)
            if(_bof3_has_gdb_index)
                add_link_options($<$<CONFIG:Debug>:LINKER:--gdb-index>)
            endif()
        endif()
    endif()
endif()

set(_bof3_use_thin_archives FALSE)
if(_bof3_thin_archives_mode STREQUAL "ON")
    set(_bof3_use_thin_archives TRUE)
elseif(_bof3_thin_archives_mode STREQUAL "AUTO" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_bof3_use_thin_archives TRUE)
endif()
if(
    _bof3_use_thin_archives
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND NOT CMAKE_CROSSCOMPILING
    AND NOT _bof3_is_release_lto
    AND CMAKE_AR
)
    set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> qcTP <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> qcTP <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> qTP <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_CXX_ARCHIVE_APPEND "<CMAKE_AR> qTP <TARGET> <LINK_FLAGS> <OBJECTS>")
    message(STATUS "bof3 thin archives: ON (${CMAKE_AR} qcTP)")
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
    AND NOT BOF3_TIME_TRACE
    AND NOT CMAKE_CXX_CLANG_TIDY
    AND NOT CMAKE_C_CLANG_TIDY
)
    if(NOT DEFINED CMAKE_UNITY_BUILD_BATCH_SIZE)
        set(CMAKE_UNITY_BUILD_BATCH_SIZE 16)
    endif()
    set(CMAKE_UNITY_BUILD ON)
endif()

set(_bof3_ipo_enabled FALSE)
set(_bof3_thinlto_cache_flags "")
if(BOF3_LTO AND NOT MINGW AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _bof3_ipo_supported OUTPUT _bof3_ipo_error)
    if(_bof3_ipo_supported)
        set(_bof3_ipo_enabled TRUE)
        if(
            CMAKE_SYSTEM_NAME STREQUAL "Linux"
            AND _bof3_fast_ld_name STREQUAL "lld"
            AND CMAKE_CXX_COMPILER_ID MATCHES "Clang"
        )
            include(CheckLinkerFlag)
            set(_bof3_thinlto_cache_dir "${CMAKE_BINARY_DIR}/.thinlto-cache")
            check_linker_flag(
                CXX
                "${_bof3_probe_ld_prefix}-flto=thin;LINKER:--thinlto-cache-dir=${_bof3_thinlto_cache_dir}"
                _bof3_has_thinlto_cache
            )
            if(_bof3_has_thinlto_cache)
                set(_bof3_thinlto_cache_flags
                    "LINKER:--thinlto-cache-dir=${_bof3_thinlto_cache_dir}"
                )
            endif()
        elseif(APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            set(_bof3_thinlto_cache_dir "${CMAKE_BINARY_DIR}/.thinlto-cache")
            set(_bof3_thinlto_cache_flags "LINKER:-cache_path_lto,${_bof3_thinlto_cache_dir}")
        endif()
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
    elseif(_bof3_thinlto_cache_flags)
        target_link_options("${target}" PRIVATE $<$<CONFIG:Release>:${_bof3_thinlto_cache_flags}>)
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
            $<$<COMPILE_LANGUAGE:C,CXX>:/W4 /WX /permissive- /Zc:inline>
            $<$<COMPILE_LANGUAGE:CXX>:/EHs-c- /GR->
    )
    if(BOF3_MSVC_FASTLINK)
        add_link_options($<$<CONFIG:Debug>:/DEBUG:FASTLINK>)
    endif()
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
        check_linker_flag(CXX "${_bof3_probe_ld_prefix}LINKER:--gc-sections" _bof3_ld_gc_ok)
        if(_bof3_ld_gc_ok)
            add_link_options($<$<CONFIG:Release>:LINKER:--gc-sections>)
        endif()
        check_linker_flag(CXX "${_bof3_probe_ld_prefix}LINKER:--icf=safe" _bof3_ld_icf_ok)
        if(_bof3_ld_icf_ok)
            add_link_options($<$<CONFIG:Release>:LINKER:--icf=safe>)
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
