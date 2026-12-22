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
target_compile_definitions(rp_core PRIVATE _DEFAULT_SOURCE $<$<BOOL:${ANDROID}>:_GNU_SOURCE>)
target_compile_options(rp_core PRIVATE -w -O2)
