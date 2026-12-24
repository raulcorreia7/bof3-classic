# Compile the GLSL shaders to a SPIR-V header at build time when glslang is available.
find_program(BOF3_GLSLANG_VALIDATOR glslangValidator)

set(_bof3_shader_sources "")
foreach(_name IN ITEMS Psx Clear Present)
    foreach(_stage IN ITEMS Vert Frag)
        string(TOLOWER "${_name}.${_stage}" _shader)
        list(APPEND _bof3_shader_sources "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/${_shader}.glsl")
    endforeach()
endforeach()
set(_bof3_shader_script "${PROJECT_SOURCE_DIR}/tools/build_shaders.py")

if(BOF3_GLSLANG_VALIDATOR)
    set(_bof3_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_bof3_spv_header "${_bof3_generated_dir}/platform/video/psx_spv.h")
    set(_bof3_spv_stamp "${_bof3_generated_dir}/platform/video/psx_spv.stamp")
    add_custom_command(
        OUTPUT "${_bof3_spv_header}" "${_bof3_spv_stamp}"
        COMMAND
            "${Python3_EXECUTABLE}" "${_bof3_shader_script}"
            --glslang "${BOF3_GLSLANG_VALIDATOR}"
            --output "${_bof3_spv_header}"
            --stamp "${_bof3_spv_stamp}"
        DEPENDS "${_bof3_shader_script}" ${_bof3_shader_sources}
        COMMENT "Compiling GLSL shaders to SPIR-V"
        VERBATIM
    )
    add_custom_target(bof3_shaders DEPENDS "${_bof3_spv_header}" "${_bof3_spv_stamp}")
    add_dependencies(bof3_classic_video bof3_shaders)
    target_sources(bof3_classic_video PRIVATE "${_bof3_spv_header}")
    target_include_directories(bof3_classic_video BEFORE PRIVATE "${_bof3_generated_dir}")
else()
    message(
        WARNING
            "glslangValidator not found: using checked-in precompiled GLSL shaders. "
            "Install glslangValidator to rebuild them from src/platform/video/shaders/*.glsl."
    )
    target_sources(bof3_classic_video PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/video/psx_spv.h")
endif()
