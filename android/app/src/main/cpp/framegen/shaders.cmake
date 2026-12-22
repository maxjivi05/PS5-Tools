set(FG_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/fg_shaders")
set(FG_SHADERS "")
file(MAKE_DIRECTORY "${FG_SHADER_DIR}")

function(fg_shader name source)
    set(output "${FG_SHADER_DIR}/${name}.inc")
    add_custom_command(
            OUTPUT "${output}"
            COMMAND "${FG_GLSLC}" --target-env=vulkan1.3 -O -fshader-stage=comp -mfmt=num -MD -MF "${output}.d" -o "${output}" "${source}"
            DEPENDS "${source}"
            DEPFILE "${output}.d"
            COMMENT "Compiling ${name}"
            VERBATIM)
    set(FG_SHADERS ${FG_SHADERS} "${output}" PARENT_SCOPE)
endfunction()

fg_shader(fg_convert "${CMAKE_CURRENT_LIST_DIR}/shaders/fg_convert.comp")
fg_shader(fg_thumb "${CMAKE_CURRENT_LIST_DIR}/shaders/fg_thumb.comp")
