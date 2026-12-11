#!/usr/bin/env bash
set -euo pipefail

target="${1:?usage: build_deps.sh host|ps5 <prefix>}"
prefix="$(realpath -m "${2:?usage: build_deps.sh host|ps5 <prefix>}")"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
work="$prefix/.work"
jobs="$(nproc 2>/dev/null || echo 4)"

if [ "$target" = "ps5" ]; then
  : "${PS5_PAYLOAD_SDK:?PS5_PAYLOAD_SDK is undefined}"
  cmake_cmd=("$PS5_PAYLOAD_SDK/bin/prospero-cmake")
  extra=()
else
  cmake_cmd=(cmake)
  extra=(-DCMAKE_POSITION_INDEPENDENT_CODE=ON)
fi

common=(
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_INSTALL_PREFIX="$prefix"
  -DCMAKE_INSTALL_LIBDIR=lib
  -DCMAKE_PREFIX_PATH="$prefix"
  -DCMAKE_FIND_ROOT_PATH="$prefix"
  -DBUILD_SHARED_LIBS=OFF
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5
)

build() {
  local name="$1"
  shift
  rm -rf "$work/$name"
  "${cmake_cmd[@]}" -S "$root/third_party/$name" -B "$work/$name" "${common[@]}" "${extra[@]}" "$@" > "$work/$name.configure.log" 2>&1 || {
    tail -40 "$work/$name.configure.log"
    exit 1
  }
  cmake --build "$work/$name" -j "$jobs" > "$work/$name.build.log" 2>&1 || {
    grep -E "error|Error" "$work/$name.build.log" | head -40
    exit 1
  }
  cmake --install "$work/$name" > /dev/null
}

mkdir -p "$work"

build zlib -DZLIB_BUILD_TESTING=OFF -DZLIB_BUILD_SHARED=OFF -DZLIB_BUILD_STATIC=ON -DZLIB_BUILD_MINIZIP=OFF
build xz -DXZ_TOOL_XZ=OFF -DXZ_TOOL_XZDEC=OFF -DXZ_TOOL_LZMADEC=OFF -DXZ_TOOL_LZMAINFO=OFF -DXZ_TOOL_SCRIPTS=OFF \
  -DXZ_DOC=OFF -DXZ_NLS=OFF -DXZ_THREADS=no -DBUILD_TESTING=OFF -DXZ_SANDBOX=no
build libarchive \
  -DENABLE_ZLIB=ON -DENABLE_LZMA=ON -DENABLE_BZip2=OFF -DENABLE_LZ4=OFF -DENABLE_LZO=OFF -DENABLE_ZSTD=OFF \
  -DENABLE_LIBB2=OFF -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_CNG=OFF \
  -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF -DENABLE_WIN32_XMLLITE=OFF -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF \
  -DENABLE_LIBGCC=OFF -DENABLE_XATTR=OFF -DENABLE_ACL=OFF -DENABLE_ICONV=OFF -DENABLE_TAR=OFF -DENABLE_CPIO=OFF \
  -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF -DENABLE_TEST=OFF -DENABLE_INSTALL=ON -DENABLE_COVERAGE=OFF \
  -DZLIB_LIBRARY="$prefix/lib/libz.a" -DZLIB_INCLUDE_DIR="$prefix/include" \
  -DLIBLZMA_LIBRARY="$prefix/lib/liblzma.a" -DLIBLZMA_INCLUDE_DIR="$prefix/include"

build mbedtls -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DMBEDTLS_FATAL_WARNINGS=OFF -DGEN_FILES=OFF \
  -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
  -DMBEDTLS_USER_CONFIG_FILE="$root/src/net/mbedtls_user.h"
rm -rf "$prefix/lib/cmake/MbedTLS"
build curl -DCMAKE_C_FLAGS="-DMBEDTLS_USER_CONFIG_FILE='\"$root/src/net/mbedtls_user.h\"'" -DBUILD_CURL_EXE=OFF -DBUILD_STATIC_LIBS=ON -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF \
  -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DCURL_DISABLE_INSTALL=OFF \
  -DHTTP_ONLY=ON -DCURL_USE_MBEDTLS=ON -DCURL_USE_OPENSSL=OFF -DCURL_ENABLE_SSL=ON \
  -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DCURL_CA_FALLBACK=OFF \
  -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF -DCURL_USE_LIBSSH=OFF -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF \
  -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DCURL_ZLIB=OFF -DCURL_USE_GSSAPI=OFF -DCURL_DISABLE_LDAP=ON \
  -DCURL_DISABLE_NTLM=ON -DCURL_DISABLE_KERBEROS_AUTH=ON -DCURL_DISABLE_NEGOTIATE_AUTH=ON \
  -DCURL_DISABLE_COOKIES=ON -DCURL_DISABLE_ALTSVC=ON -DCURL_DISABLE_HSTS=ON -DCURL_DISABLE_NETRC=ON \
  -DENABLE_UNIX_SOCKETS=OFF -DENABLE_IPV6=OFF -DCURL_USE_PKGCONFIG=OFF \
  -DMBEDTLS_INCLUDE_DIR="$prefix/include" -DMBEDTLS_LIBRARY="$prefix/lib/libmbedtls.a" \
  -DMBEDX509_LIBRARY="$prefix/lib/libmbedx509.a" -DMBEDCRYPTO_LIBRARY="$prefix/lib/libmbedcrypto.a"

rm -rf "$work"
find "$prefix/lib" -maxdepth 1 \( -name '*.so*' -o -name '*.dylib' \) -delete
echo "deps: $target -> $prefix"
