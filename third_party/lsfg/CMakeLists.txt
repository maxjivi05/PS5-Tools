add_library(lsfg_shaders STATIC shaders/lsfg_dll.cpp shaders/lsfg_dxbc.cpp shaders/lsfg_spirv.cpp)
target_include_directories(lsfg_shaders PUBLIC shaders)
target_link_libraries(lsfg_shaders PRIVATE dxbc)

if(LSFG_CHAIN)
    set(LSFG_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${LSFG_SHADER_DIR}")
    set(LSFG_REDUCE "${CMAKE_CURRENT_SOURCE_DIR}/chain/lsfg4_reduce.comp")
    foreach(variant frame mip)
        set(output "${LSFG_SHADER_DIR}/lsfg4_reduce_${variant}.inc")
        string(TOUPPER "FROM_${variant}" define)
        add_custom_command(OUTPUT "${output}"
            COMMAND "${LSFG_GLSLC}" --target-env=vulkan1.1 -O -mfmt=c "-D${define}" -o "${output}" "${LSFG_REDUCE}"
            DEPENDS "${LSFG_REDUCE}")
        list(APPEND LSFG_INCLUDES "${output}")
    endforeach()
    add_library(lsfg_chain STATIC
        chain/lsfg4_chain.cpp
        chain/lsfg_alpha.cpp
        chain/lsfg_beta.cpp
        chain/lsfg_chain.cpp
        chain/lsfg_common.cpp
        chain/lsfg_delta.cpp
        chain/lsfg_gamma.cpp
        chain/lsfg_generate.cpp
        chain/lsfg_mipmaps.cpp
        chain/lsfg_shaders.cpp
        chain/lsfg_vkd.cpp
        ${LSFG_INCLUDES})
    target_include_directories(lsfg_chain PUBLIC chain PRIVATE "${LSFG_SHADER_DIR}")
    target_link_libraries(lsfg_chain PUBLIC lsfg_shaders)
endif()

foreach(target lsfg_shaders lsfg_chain)
    if(TARGET ${target})
        set_target_properties(${target} PROPERTIES
            CXX_STANDARD 20
            CXX_STANDARD_REQUIRED ON
            CXX_VISIBILITY_PRESET hidden
            POSITION_INDEPENDENT_CODE ON)
        target_compile_options(${target} PRIVATE -O2 -Wall -Wextra)
    endif()
endforeach()
