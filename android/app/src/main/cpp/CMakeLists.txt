cmake_minimum_required(VERSION 3.22.1)
project(ps5tools_tailnet C CXX)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(PU "${REPO_ROOT}/third_party/ps5upload")
set(TN "${PU}/tailnet")
set(BEARSSL "${PU}/third_party/bearssl")
set(LWIP "${PU}/third_party/lwip")
set(MONO "${PU}/third_party/ava1/c/third_party/monocypher")

foreach(required IN ITEMS
        "${TN}/include/tailnet.h"
        "${BEARSSL}/inc/bearssl.h"
        "${LWIP}/src/include/lwip/tcp.h"
        "${MONO}/monocypher.c")
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "Missing ${required}: run git submodule update --init --recursive third_party/ps5upload")
    endif()
endforeach()

set(TN_NAMES crypto json util keys net noise hpack wg disco ip derp dp fwd os h2 netmap control tailnet)
set(TN_SRCS "")
foreach(name IN LISTS TN_NAMES)
    list(APPEND TN_SRCS "${TN}/src/${name}.c")
endforeach()

set(LWIP_NAMES init def inet_chksum ip mem memp netif pbuf tcp tcp_in tcp_out timeouts ipv4/ip4 ipv4/ip4_addr)
set(LWIP_SRCS "")
foreach(name IN LISTS LWIP_NAMES)
    list(APPEND LWIP_SRCS "${LWIP}/src/core/${name}.c")
endforeach()

file(GLOB BEARSSL_SRCS "${BEARSSL}/src/*/*.c")
list(SORT BEARSSL_SRCS)

add_library(tailnet_core STATIC ${TN_SRCS} ${LWIP_SRCS} ${BEARSSL_SRCS} "${MONO}/monocypher.c")
set_target_properties(tailnet_core PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON)
target_include_directories(tailnet_core
        PUBLIC "${TN}/include"
        PRIVATE "${TN}/src" "${TN}/lwip-port" "${MONO}" "${BEARSSL}/inc" "${BEARSSL}/src" "${LWIP}/src/include")
target_compile_definitions(tailnet_core PRIVATE
        _DEFAULT_SOURCE
        BR_USE_URANDOM=0
        BR_USE_GETENTROPY=0
        LWIP_NOASSERT)
target_compile_options(tailnet_core PRIVATE -w -O2)

add_library(ps5tools_tailnet SHARED tailnet_jni.c)
set_target_properties(ps5tools_tailnet PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
target_compile_definitions(ps5tools_tailnet PRIVATE _DEFAULT_SOURCE)
target_compile_options(ps5tools_tailnet PRIVATE -Wall -Wextra -Werror)
target_link_libraries(ps5tools_tailnet PRIVATE tailnet_core log)
target_link_options(ps5tools_tailnet PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections")

set(MBED "${REPO_ROOT}/third_party/mbedtls")
set(RP "${REPO_ROOT}/src/rp")
file(GLOB MBED_SRCS "${MBED}/library/*.c")
list(FILTER MBED_SRCS EXCLUDE REGEX "/(ssl_|x509|pkcs7|debug|mps_|net_sockets|timing)[^/]*\\.c$")
list(SORT MBED_SRCS)
set(RP_NAMES rp_regist rp_ddp rp_net rp_keys rp_json rp_crypt rp_session rp_proto rp_takion rp_feedback rp_fec rp_av rp_stream)
set(RP_SRCS "")
foreach(name IN LISTS RP_NAMES)
    list(APPEND RP_SRCS "${RP}/${name}.c")
endforeach()
add_library(rp_core STATIC ${MBED_SRCS} ${RP_SRCS})
set_target_properties(rp_core PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON)
target_include_directories(rp_core PUBLIC "${RP}" "${MBED}/include" PRIVATE "${MBED}/library")
target_compile_definitions(rp_core PRIVATE _DEFAULT_SOURCE _GNU_SOURCE)
target_compile_options(rp_core PRIVATE -w -O2)

add_library(ps5tools_rp SHARED rp_jni.c rp_player.c)
set_target_properties(ps5tools_rp PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
target_compile_options(ps5tools_rp PRIVATE -Wall -Wextra -Werror)
target_link_libraries(ps5tools_rp PRIVATE rp_core mediandk aaudio android log)
target_link_options(ps5tools_rp PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections")

set(ZFG "${REPO_ROOT}/third_party/zerofg")
if(NOT EXISTS "${ZFG}/include/zerofg/zerofg.h")
    message(FATAL_ERROR "Missing ${ZFG}: run git submodule update --init third_party/zerofg")
endif()
find_program(FG_GLSLC glslc PATHS "${ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG}" NO_DEFAULT_PATH REQUIRED)
include(framegen/shaders.cmake)

add_library(ps5tools_fg SHARED
        framegen/fg_core.cpp
        framegen/fg_input.cpp
        framegen/fg_jni.cpp
        framegen/fg_output.cpp
        framegen/fg_vk.cpp
        framegen/fg_zerofg.cpp
        ${ZFG_SRCS}
        ${FG_SHADERS})
set_target_properties(ps5tools_fg PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden)
target_include_directories(ps5tools_fg PRIVATE framegen "${ZFG}/include" "${ZFG}/src" "${FG_SHADER_DIR}")
target_compile_definitions(ps5tools_fg PRIVATE VK_USE_PLATFORM_ANDROID_KHR)
target_compile_options(ps5tools_fg PRIVATE -O2)
set_source_files_properties(framegen/fg_core.cpp framegen/fg_input.cpp framegen/fg_jni.cpp framegen/fg_output.cpp framegen/fg_vk.cpp
        framegen/fg_zerofg.cpp PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror;-Wno-missing-field-initializers")
target_link_libraries(ps5tools_fg PRIVATE mediandk nativewindow android log dl)
target_link_options(ps5tools_fg PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections")
