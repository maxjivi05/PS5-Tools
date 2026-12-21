set(FG_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/fg_shaders")
set(FG_SHADERS "")
file(MAKE_DIRECTORY "${FG_SHADER_DIR}")

function(fg_shader name source)
    set(output "${FG_SHADER_DIR}/${name}.inc")
    add_custom_command(
            OUTPUT "${output}"
            COMMAND "${FG_GLSLC}" --target-env=vulkan1.3 -O -fshader-stage=comp -mfmt=num -MD -MF "${output}.d" ${ARGN} -o "${output}" "${source}"
            DEPENDS "${source}"
            DEPFILE "${output}.d"
            COMMENT "Compiling ${name}"
            VERBATIM)
    set(FG_SHADERS ${FG_SHADERS} "${output}" PARENT_SCOPE)
endfunction()

macro(zfg_shader name source)
    fg_shader(${name} "${ZFG}/shaders/${source}" ${ARGN})
    file(CONFIGURE OUTPUT "${FG_SHADER_DIR}/${name}.h"
            CONTENT "#pragma once\n#include <cstdint>\ninline constexpr uint32_t zerofg_${name}_spv[] = {\n#include \"${name}.inc\"\n};\n")
endmacro()

set(ZFG_TILES -DZFG_DF_CLIST_COUNT=1)
zfg_shader(rc3_crop rc3/crop.comp)
foreach(pass down up patch_sg patch_wg patch_q dense clist cut cam halo)
    zfg_shader(df_${pass} df/df_${pass}.comp ${ZFG_TILES})
endforeach()
zfg_shader(df_final df/df_final.comp -DZFG_DF_IMAGE_OUT=1 ${ZFG_TILES})
zfg_shader(df_final_phase df/df_final.comp -DZFG_DF_IMAGE_OUT=1 -DZFG_PHASE=1 ${ZFG_TILES})
zfg_shader(df_clean_t df/df_clean_t.comp -DZFG_DF_IMAGE_OUT=1)
zfg_shader(df_patch_q8 df/df_patch_q.comp -DZFG_DF_LANES=8)
foreach(pass occupancy prep compose)
    zfg_shader(hud_${pass} hud/hud_${pass}.comp)
endforeach()
fg_shader(fg_convert "${CMAKE_CURRENT_LIST_DIR}/shaders/fg_convert.comp")
fg_shader(fg_thumb "${CMAKE_CURRENT_LIST_DIR}/shaders/fg_thumb.comp")

set(ZFG_SRCS
        "${ZFG}/src/zerofg.cc"
        "${ZFG}/src/df/df_context.cc"
        "${ZFG}/src/hud/hud_layer.cc")
