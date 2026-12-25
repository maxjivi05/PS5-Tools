#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
version="$(cat "$root/VERSION")"
work="$root/build/linux"
app="$work/AppDir"
name="PS5-Tools-Remote-$version-x86_64.AppImage"
out="$root/dist/$name"

test -f "$root/dist/homebrew/PS5-Tools/eboot.elf" || {
  echo "dist/homebrew/PS5-Tools/eboot.elf is missing: run make homebrew first" >&2
  exit 1
}

"$root/tools/fetch.sh" https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
  ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0 "$work/tools/appimagetool"
"$root/tools/fetch.sh" https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
  2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d "$work/tools/runtime"
chmod +x "$work/tools/appimagetool"

(cd "$root/android" && ./gradlew --no-daemon :desktop:createDistributable)

rm -rf "$root/build/linux/AppDir"
mkdir -p "$app/usr/share/doc/ps5-tools-remote"
cp -r "$root/android/desktop/build/compose/binaries/main/app/ps5-tools-remote/." "$app/usr/"
cp "$root/LICENSE" "$root/CREDITS.md" "$app/usr/share/doc/ps5-tools-remote/"
cp "$work/h264/COPYING.LGPLv2.1" "$app/usr/share/doc/ps5-tools-remote/FFmpeg-COPYING.LGPLv2.1"
cp "$root/android/desktop/ps5-tools-remote.desktop" "$app/"
cp "$root/art/icon0.png" "$app/ps5-tools-remote.png"
ln -s ps5-tools-remote.png "$app/.DirIcon"
ln -s usr/bin/ps5-tools-remote "$app/AppRun"

ARCH=x86_64 "$work/tools/appimagetool" --appimage-extract-and-run --no-appstream --runtime-file "$work/tools/runtime" "$app" "$work/$name"
mv -f "$work/$name" "$out"

cd "$root/dist"
touch SHA256SUMS
sed -i "\|  $name\$|d" SHA256SUMS
sha256sum "$name" >> SHA256SUMS
