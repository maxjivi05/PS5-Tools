#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
work="$root/build/windows"
cross=x86_64-w64-mingw32
jni="${JAVA_HOME:?JAVA_HOME must point to a JDK 17}/include"

"$root/tools/build_h264.sh" "$work/h264" windows
cmake -S "$root/android/desktop/src/main/cpp" -B "$work/native" -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_C_COMPILER="$cross-gcc-posix" -DCMAKE_RC_COMPILER="$cross-windres" -DH264_DIR="$work/h264" -DJNI_HEADERS="$jni" > "$work/native.log"
cmake --build "$work/native" --parallel
mkdir -p "$work/files/python"
"$root/tools/fetch.sh" https://www.python.org/ftp/python/3.13.11/python-3.13.11-embed-amd64.zip \
  1ec066fb61ba5e8c73e29e048cd07c26850f74585e3a116005135b31b8004890 "$work/python.zip"
unzip -q -o "$work/python.zip" -d "$work/files/python"
mkdir -p "$work/tests"
$cross-strip --strip-unneeded -o "$work/files/ps5tools_rp.dll" "$work/native/libps5tools_rp.dll"
for name in avcodec-61.dll avutil-59.dll; do
  $cross-strip --strip-unneeded -o "$work/files/$name" "$work/h264/bin/$name"
done
cp "$work/native/picture_test.exe" "$work/native/net_test.exe" "$work/tests/"
cp "$work/h264/COPYING.LGPLv2.1" "$work/files/FFmpeg-COPYING.LGPLv2.1"
python3 "$root/tools/check_windows_imports.py" "$cross-objdump" "$work/files"
