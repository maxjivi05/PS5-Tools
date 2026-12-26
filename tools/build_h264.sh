#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
version=7.1.6
sum=d1406dea139dba8b99409d78222272fe25fe30cc5dad7e11c70874f45e4ed17f
prefix="$(realpath -m "${1:?usage: build_h264.sh <prefix> [windows]}")"
target="${2:-linux}"
if [ "$target" = windows ]; then
  system=(--enable-cross-compile --cross-prefix=x86_64-w64-mingw32- --arch=x86_64 --target-os=mingw32 --extra-ldflags=-static-libgcc
    "--extra-libs=-Wl,-Bstatic -lwinpthread -Wl,-Bdynamic")
else
  system=("--extra-ldflags=-Wl,-rpath,\\\$\$ORIGIN")
fi
stamp="$prefix/version"
built="$version ${system[*]}"

[ "$(cat "$stamp" 2> /dev/null)" = "$built" ] && exit 0

archive="$prefix.work/ffmpeg-$version.tar.xz"
"$root/tools/fetch.sh" "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" "$sum" "$archive"
tar -xf "$archive" -C "$prefix.work"
cd "$prefix.work/ffmpeg-$version"
./configure --prefix="$prefix" --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-avdevice \
  --disable-avformat --disable-avfilter --disable-swscale --disable-swresample --disable-postproc --disable-network --disable-x86asm \
  --disable-static --enable-shared --enable-decoder=h264 "${system[@]}" > configure.log
make -j "$(nproc)" > make.log 2>&1 || {
  tail -40 make.log
  exit 1
}
make install > install.log
cp COPYING.LGPLv2.1 "$prefix/"
echo "$built" > "$stamp"
