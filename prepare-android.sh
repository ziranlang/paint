#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."

# Builds static Cairo and Pixman for the Android ABIs into the Android
# dependency root, whose pkg-config metadata android/packages.sh resolves for
# links. The versions and archive digests match the browser build in
# tools/web/cairo.sh, so painting draws the same pixels on every target.
# PNG comes from the checksum-pinned android/png.sh and zlib from the NDK.
root=$PWD
cache=$root/build/dependencies/android-paint
deps=${ZIRAN_ANDROID_DEPS:-$root/build/android-deps}
case "$deps" in /*) ;; *) deps=$root/$deps ;; esac
sdk=${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}}
ndk=${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -1)}
toolchain=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
test -d "$toolchain" || { echo "Android NDK not found under $sdk/ndk" >&2; exit 1; }
ndk=$(realpath "$ndk")
toolchain=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
command -v meson >/dev/null || { echo "meson is required to build Cairo for Android" >&2; exit 1; }

cairo_version=1.18.6
cairo_digest=1c767308174337a74694da0f3ec069c271452163a1ef4540964c50c301f157d4
pixman_version=0.46.4
pixman_digest=a098c33924754ad43f981b740f6d576c70f9ed1006e12221b1845431ebce1239

fetch() {
    name=$1
    digest=$2
    archive=$cache/$name.tar.xz
    mkdir -p "$cache"
    if [ ! -f "$archive" ]; then
        curl -fsSL -o "$archive.download" "https://cairographics.org/releases/$name.tar.xz"
        printf '%s  %s\n' "$digest" "$archive.download" | sha256sum -c -
        mv "$archive.download" "$archive"
    fi
    printf '%s  %s\n' "$digest" "$archive" | sha256sum -c -
    if [ ! -f "$cache/$name/meson.build" ]; then
        rm -rf "$cache/$name"
        mkdir -p "$cache/$name"
        tar -xJf "$archive" --strip-components=1 -C "$cache/$name"
    fi
}

fetch "pixman-$pixman_version" "$pixman_digest"
fetch "cairo-$cairo_version" "$cairo_digest"
zlib_version=$(sed -n 's/^#define ZLIB_VERSION "\([0-9.]*\).*/\1/p' \
    "$toolchain/../sysroot/usr/include/zlib.h")

for abi in ${ZIRAN_ANDROID_ABIS:-armeabi-v7a arm64-v8a}; do
    case "$abi" in
        armeabi-v7a) cc=armv7a-linux-androideabi21-clang; family=arm; cpu=armv7 ;;
        arm64-v8a) cc=aarch64-linux-android21-clang; family=aarch64; cpu=aarch64 ;;
        x86) cc=i686-linux-android21-clang; family=x86; cpu=i686 ;;
        x86_64) cc=x86_64-linux-android21-clang; family=x86_64; cpu=x86_64 ;;
        *) echo "unsupported Android ABI: $abi" >&2; exit 1 ;;
    esac
    prefix=$deps/$abi
    tree=$cache/$abi
    mkdir -p "$prefix/lib/pkgconfig" "$prefix/include/libpng16" "$prefix/share" "$tree"
    # Cairo's metadata requires libpng and zlib; describe the pinned static
    # libpng and the NDK's system zlib so static links resolve them.
    png=$(sh android/png.sh "$abi" "$ndk")
    cp "$png/libpng.a" "$prefix/lib/libpng16.a"
    cp "$png"/include/*.h "$prefix/include/libpng16/"
    cat > "$prefix/lib/pkgconfig/zlib.pc" <<EOF
Name: zlib
Description: zlib from the Android NDK system libraries
Version: $zlib_version
Libs: -lz
EOF
    cat > "$prefix/lib/pkgconfig/libpng.pc" <<EOF
prefix=$prefix
libdir=\${prefix}/lib
includedir=\${prefix}/include/libpng16

Name: libpng
Description: PNG library built by android/png.sh
Version: 1.6.58
Requires.private: zlib
Libs: -L\${libdir} -lpng16
Cflags: -I\${includedir}
EOF
    cp "$prefix/lib/pkgconfig/libpng.pc" "$prefix/lib/pkgconfig/libpng16.pc"
    cat > "$tree/cross.ini" <<EOF
[binaries]
c = '$toolchain/$cc'
ar = '$toolchain/llvm-ar'
strip = '$toolchain/llvm-strip'
pkg-config = 'pkg-config'

[host_machine]
system = 'android'
cpu_family = '$family'
cpu = '$cpu'
endian = 'little'

[properties]
needs_exe_wrapper = true
pkg_config_libdir = ['$prefix/lib/pkgconfig']

[built-in options]
c_args = ['-ffunction-sections', '-fdata-sections', '-ffile-prefix-map=$root=.', '-ffile-prefix-map=$ndk=/ziran-android-ndk']
EOF
    unset PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR
    configure() {
        library=$1
        source=$cache/$2
        shift 2
        configuration=$(printf '%s\n' "$(sha256sum < "$tree/cross.ini")" "$prefix" "$@")
        build=$tree/$library
        if [ ! -f "$build/.ziran-configure" ] ||
            [ "$(cat "$build/.ziran-configure")" != "$configuration" ]; then
            rm -rf "$build"
            meson setup "$build" "$source" \
                --cross-file "$tree/cross.ini" --prefix "$prefix" --libdir lib \
                --wrap-mode nofallback --default-library static --buildtype release \
                -Db_staticpic=true -Dauto_features=disabled "$@"
            printf '%s\n' "$configuration" > "$build/.ziran-configure"
        fi
        meson compile -C "$build" -j 2
        meson install -C "$build" --no-rebuild --quiet
    }
    configure pixman "pixman-$pixman_version"
    configure cairo "cairo-$cairo_version" -Dpng=enabled -Dzlib=enabled -Dtests=disabled
    {
        printf 'Cairo %s\nhttps://cairographics.org/releases/cairo-%s.tar.xz\n\n' \
            "$cairo_version" "$cairo_version"
        cat "$cache/cairo-$cairo_version/COPYING" \
            "$cache/cairo-$cairo_version/COPYING-MPL-1.1" \
            "$cache/cairo-$cairo_version/COPYING-LGPL-2.1"
        printf '\nPixman %s\nhttps://cairographics.org/releases/pixman-%s.tar.xz\n\n' \
            "$pixman_version" "$pixman_version"
        cat "$cache/pixman-$pixman_version/COPYING"
    } > "$prefix/share/cairo-licenses.txt"
done
echo "Android paint dependencies ready under $deps"
