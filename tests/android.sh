#!/bin/sh
# Android regression: a painting program's Android build links the paint
# service, and its C renderer compiles and links against the prepared Cairo.
# Run from anywhere after `sh modules/paint/prepare-android.sh`.
set -eu
cd "$(dirname "$0")/../../.."
root=$PWD
export ZIRAN_ROOT=$root
compiler=${BUILD_DIR:-build}/ziran-compile
case "$compiler" in /*) ;; *) compiler=$root/$compiler ;; esac
sdk=${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}}
ndk=${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -1)}
toolchain=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
test -d "$toolchain" || { echo "Android NDK not found under $sdk/ndk" >&2; exit 1; }
work=$(mktemp -d "${TMPDIR:-/tmp}/paint-android.XXXXXX")
trap 'rm -rf "$work"' EXIT
fail() { echo "paint Android regression: $*" >&2; exit 1; }

./ziran build modules/paint/tests/android-consumer.ts -o "$work/consumer.zx" >/dev/null
"$compiler" services "$work/consumer.zx" --sdk-from modules/paint/tests/android-consumer.ts \
    --target android -o "$work/services"
for file in native.c engine.c ink.c; do
    grep -qx "$root/modules/paint/$file" "$work/services/services.sources" ||
        fail "the Android provider does not list $file"
done
for package in cairo cairo-pdf cairo-png; do
    grep -qx "$package" "$work/services/services.packages" || fail "missing package $package"
done
grep -q '^z	paint$' "$work/services/services.libraries" || fail "missing the NDK zlib"

for abi in ${ZIRAN_ANDROID_ABIS:-armeabi-v7a arm64-v8a}; do
    case "$abi" in
        armeabi-v7a) cc=armv7a-linux-androideabi21-clang ;;
        arm64-v8a) cc=aarch64-linux-android21-clang ;;
        x86) cc=i686-linux-android21-clang ;;
        x86_64) cc=x86_64-linux-android21-clang ;;
        *) fail "unsupported ABI $abi" ;;
    esac
    flags=$(sh android/packages.sh "$abi" "$work/services/services.packages")
    set --
    for flag in $flags; do
        case "$flag" in -L*|-l*|-Wl,*|*.a|*.so) ;; *) set -- "$@" "$flag" ;; esac
    done
    objects=
    for file in native.c engine.c ink.c; do
        "$toolchain/$cc" -std=gnu11 -O2 -fPIC -Wall -Wextra -Wno-unused-parameter -c \
            -I"$root/src" -I"$root/modules/host" -include "$work/services/services.h" "$@" \
            "modules/paint/$file" -o "$work/$abi-$file.o"
        objects="$objects $work/$abi-$file.o"
    done
    # Runtime entry points come from the app library; every renderer
    # dependency must resolve from the Android packages and NDK libraries.
    "$toolchain/$cc" -shared -o "$work/$abi-paint.so" $objects $flags -lz \
        -Wl,--no-undefined -Wl,--warn-unresolved-symbols 2>"$work/$abi-link.txt" ||
        { cat "$work/$abi-link.txt" >&2; fail "$abi link failed"; }
    unresolved=$(grep -o "undefined symbol: [A-Za-z0-9_]*" "$work/$abi-link.txt" |
        sed 's/undefined symbol: //' | grep -v '^zxv\?_' | sort -u || true)
    [ -z "$unresolved" ] || fail "$abi leaves renderer symbols unresolved: $unresolved"
    echo "paint Android $abi: provider sources compile and Cairo links"
done
