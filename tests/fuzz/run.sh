#!/bin/bash
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
out=build/fuzz
host=build/host
secs=${FUZZ_SECONDS:-120}
targets=${FUZZ_TARGETS:-"json tar arc vfs http ftp sftp shell misc"}
cc=${CC:-gcc}

if [ ! -f "$host/deps/lib/libarchive.a" ] || [ ! -f "$host/obj/gen/assets.o" ]; then
    make TARGET=host
fi

san="-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=undefined,float-cast-overflow"
cflags="-O1 -g -std=gnu11 -fno-omit-frame-pointer -pthread $san -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation"
cflags="$cflags -I$host/deps/include -DWOLFSSL_USER_SETTINGS -isystem src/toolbox -isystem third_party/wolfssl"
cflags="$cflags -isystem third_party/wolfssh -DPS5T_VERSION=\"fuzz\""
cov="-fsanitize-coverage=trace-pc"

mkdir -p "$out/obj" "$out/bin" "$out/out"
objs=()
for src in src/*.c src/core/*.c src/cloud/*.c src/features/*.c src/toolbox/*.c src/net/https_common.c \
           src/net/https_curl.c src/net/httpd.c src/net/oauth_device.c src/platform/platform_common.c \
           src/platform/platform_host.c; do
    [ "$src" = src/main.c ] && continue
    obj="$out/obj/$(echo "$src" | tr / _).o"
    if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ -n "$(find src -name '*.h' -newer "$obj" -print -quit)" ]; then
        $cc $cflags $cov -c -o "$obj" "$src"
    fi
    objs+=("$obj")
done
rm -f "$out/libps5t.a"
ar rcs "$out/libps5t.a" "${objs[@]}"

rm -f "$out/libtp.a"
find "$host/obj/tp" -name '*.o' | sort | xargs ar rcs "$out/libtp.a"
libs="-Wl,--start-group $out/libps5t.a $out/libtp.a -Wl,--end-group"
libs="$libs $host/obj/gen/assets.o $host/obj/gen/cacert.o $host/deps/lib/libarchive.a $host/deps/lib/liblzma.a"
libs="$libs $host/deps/lib/libz.a $host/deps/lib/libcurl.a $host/deps/lib/libmbedtls.a $host/deps/lib/libmbedx509.a"
libs="$libs $host/deps/lib/libmbedcrypto.a $host/deps/lib/libeverest.a $host/deps/lib/libp256m.a"

for t in $targets; do
    $cc $cflags $cov -o "$out/bin/fuzz_$t" "tests/fuzz/fuzz_$t.c" $libs -lm -pthread
done

if [ "${FUZZ_BUILD_ONLY:-0}" = 1 ]; then
    exit 0
fi

export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1:allocator_may_return_null=1}
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}
sandbox=()
if command -v bwrap >/dev/null 2>&1 && bwrap --dev-bind / / --unshare-net true 2>/dev/null; then
    sandbox=(bwrap --dev-bind / / --unshare-net --ro-bind "$root" "$root" --bind "$root/$out" "$root/$out" --chdir "$root")
fi

run_one() {
    "${sandbox[@]}" "$out/bin/fuzz_$1" -t "$secs" -o "$out/out" ${FUZZ_ARGS:-} 2>&1 | grep -av '^\[ps5-tools\]' >"$out/fuzz_$1.log"
    return "${PIPESTATUS[0]}"
}

if [ -d "$root/$out/work" ]; then
    chmod -R u+rwx "$root/$out/work"
    rm -rf "$root/$out/work"
fi

status=0
pids=()
for t in $targets; do
    run_one "$t" &
    pids+=($!)
done
i=0
for t in $targets; do
    if wait "${pids[$i]}"; then
        tail -n 1 "$out/fuzz_$t.log"
    else
        status=1
        echo "fuzz_$t FAILED, see $out/fuzz_$t.log"
        grep -m 3 -E "ERROR|runtime error|input saved" "$out/fuzz_$t.log" || true
    fi
    i=$((i + 1))
done
exit $status
