file(GLOB DXBC_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/src/dxbc/*.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/spirv/*.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/util/*.cpp")

add_library(dxbc STATIC ${DXBC_SOURCES})
set_target_properties(dxbc PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON)
target_compile_options(dxbc PRIVATE -O2 -w)
target_include_directories(dxbc SYSTEM PUBLIC include/dxbc include/spirv include/util include/dxvk)
