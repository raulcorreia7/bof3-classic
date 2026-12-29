# Build metadata and SPIR-V shader compilation helpers.

set(BOF3_BUILD_COMMIT "" CACHE STRING "Full Git commit SHA embedded in build info (defaults to HEAD)")
find_package(Git QUIET)

function(bof3_resolve_build_info)
    set(BOF3_BUILD_TYPE_EXPR "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>" PARENT_SCOPE)
    set(BOF3_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}" PARENT_SCOPE)
    set(BOF3_BUILD_TARGET "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}" PARENT_SCOPE)
endfunction()

function(bof3_add_build_info_header target)
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_hdr "${_dir}/app/classic/build_info_git.h")
    set(_stamp "${_dir}/.build-info.stamp")
    set(_script "${PROJECT_SOURCE_DIR}/tools/build_info.py")
    add_custom_target(bof3_build_info_force COMMAND "${CMAKE_COMMAND}" -E touch "${_stamp}" BYPRODUCTS "${_stamp}" VERBATIM)
    add_custom_command(
        OUTPUT "${_hdr}"
        COMMAND "${Python3_EXECUTABLE}" "${_script}" --source-dir "${PROJECT_SOURCE_DIR}"
            --git "${GIT_EXECUTABLE}" --commit "${BOF3_BUILD_COMMIT}" --output "${_hdr}"
        DEPENDS "${_stamp}" "${_script}"
        COMMENT "Updating Git build info" VERBATIM
    )
    add_custom_target(bof3_build_info DEPENDS "${_hdr}")
    add_dependencies(bof3_build_info bof3_build_info_force)
    add_dependencies("${target}" bof3_build_info)
    target_sources("${target}" PRIVATE "${_hdr}")
    target_include_directories("${target}" PRIVATE "${_dir}")
endfunction()

function(bof3_add_shaders target)
    find_program(BOF3_GLSLANG_VALIDATOR glslangValidator)
    if(NOT BOF3_GLSLANG_VALIDATOR)
        message(WARNING "glslangValidator not found: using checked-in precompiled GLSL shaders.")
        target_sources("${target}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/video/psx_spv.h")
        return()
    endif()
    set(_srcs "")
    foreach(_name IN ITEMS Psx Clear Present)
        foreach(_stage IN ITEMS Vert Frag)
            string(TOLOWER "${_name}.${_stage}" _shader)
            list(APPEND _srcs "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/${_shader}.glsl")
        endforeach()
    endforeach()
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_hdr "${_dir}/platform/video/psx_spv.h")
    set(_stamp "${_dir}/platform/video/psx_spv.stamp")
    set(_script "${PROJECT_SOURCE_DIR}/tools/build_shaders.py")
    add_custom_command(
        OUTPUT "${_hdr}" "${_stamp}"
        COMMAND "${Python3_EXECUTABLE}" "${_script}" --glslang "${BOF3_GLSLANG_VALIDATOR}" --output "${_hdr}" --stamp "${_stamp}"
        DEPENDS "${_script}" ${_srcs}
        COMMENT "Compiling GLSL shaders to SPIR-V" VERBATIM
    )
    add_custom_target(bof3_shaders DEPENDS "${_hdr}" "${_stamp}")
    add_dependencies("${target}" bof3_shaders)
    target_sources("${target}" PRIVATE "${_hdr}")
    target_include_directories("${target}" BEFORE PRIVATE "${_dir}")
endfunction()
