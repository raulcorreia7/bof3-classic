# Resolve compiler metadata embedded by --version and --build-info.
# The Git commit is read by a build-time generated header so commits do not reconfigure CMake.

set(BOF3_BUILD_COMMIT ""
    CACHE STRING "Full Git commit SHA embedded in build info (defaults to HEAD from Git)")

find_package(Git QUIET)
if(NOT GIT_FOUND)
    set(GIT_EXECUTABLE "")
endif()

function(bof3_resolve_build_info)
    set(BOF3_BUILD_TYPE_EXPR
        "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>"
        PARENT_SCOPE
    )
    set(BOF3_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}" PARENT_SCOPE)
    set(BOF3_BUILD_TARGET "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}" PARENT_SCOPE)
endfunction()

function(bof3_add_build_info_header target)
    set(_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_header "${_generated_dir}/app/classic/build_info_git.h")
    set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/generated/.build-info.stamp")
    set(_script "${PROJECT_SOURCE_DIR}/tools/build_info.py")
    # The always-run stamp refreshes Git HEAD every build; write-if-changed keeps restat quiet.
    add_custom_target(
        bof3_build_info_force
        COMMAND "${CMAKE_COMMAND}" -E touch "${_stamp}"
        BYPRODUCTS "${_stamp}"
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${_header}"
        COMMAND
            "${Python3_EXECUTABLE}" "${_script}"
            --source-dir "${PROJECT_SOURCE_DIR}"
            --git "${GIT_EXECUTABLE}"
            --commit "${BOF3_BUILD_COMMIT}"
            --output "${_header}"
        DEPENDS "${_stamp}" "${_script}"
        COMMENT "Updating Git build info"
        VERBATIM
    )
    add_custom_target(bof3_build_info DEPENDS "${_header}")
    add_dependencies(bof3_build_info bof3_build_info_force)
    add_dependencies("${target}" bof3_build_info)
    target_sources("${target}" PRIVATE "${_header}")
    target_include_directories("${target}" PRIVATE "${_generated_dir}")
endfunction()
