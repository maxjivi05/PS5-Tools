cmake_minimum_required(VERSION 3.22.1)
project(ps5tools_desktop C)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(APP_CPP "${REPO_ROOT}/android/app/src/main/cpp")
include("${APP_CPP}/rp_core.cmake")

if(WIN32)
    set(JNI_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/win" "${JNI_HEADERS}")
    add_link_options(-static-libgcc -static)
else()
    find_package(JNI REQUIRED COMPONENTS JVM)
endif()
find_package(Threads REQUIRED)
find_library(AVCODEC avcodec PATHS "${H264_DIR}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
find_library(AVUTIL avutil PATHS "${H264_DIR}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)

add_library(picture STATIC picture.c)
set_target_properties(picture PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(picture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE "${H264_DIR}/include")
target_link_libraries(picture PUBLIC "${AVCODEC}" "${AVUTIL}" Threads::Threads)

add_library(ps5tools_rp SHARED "${APP_CPP}/rp_jni.c" rp_frames.c)
target_include_directories(ps5tools_rp PRIVATE ${JNI_INCLUDE_DIRS})
target_link_libraries(ps5tools_rp PRIVATE rp_core picture)
target_link_options(ps5tools_rp PRIVATE "-Wl,--gc-sections" "-Wl,--no-undefined")

add_executable(picture_test ../../test/cpp/picture_test.c)
target_link_libraries(picture_test PRIVATE picture)

add_executable(net_test ../../test/cpp/net_test.c)
target_link_libraries(net_test PRIVATE rp_core Threads::Threads)

foreach(name IN ITEMS picture ps5tools_rp picture_test net_test)
    set_target_properties(${name} PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS OFF
            BUILD_WITH_INSTALL_RPATH ON
            INSTALL_RPATH "$ORIGIN")
    target_compile_definitions(${name} PRIVATE _DEFAULT_SOURCE)
    target_compile_options(${name} PRIVATE -O2 -Wall -Wextra -Werror)
endforeach()
set_target_properties(picture_test PROPERTIES INSTALL_RPATH "${H264_DIR}/lib")
