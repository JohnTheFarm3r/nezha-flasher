#!/usr/bin/env bash
# Builds adb, fastboot, make_f2fs and mke2fs for Android (arm64) from source and puts them in the app as native
# libraries, the only place Android lets an app run its own programs from. Run on Linux or in WSL.
#
#   ANDROID_NDK_HOME=~/android-ndk android/tools/build_platform_tools.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$HERE/../app/src/main/jniLibs/arm64-v8a"
WORK="${WORK:-$HOME/.cache/nezha-platform-tools}"
NDK="${ANDROID_NDK_HOME:-$HOME/android-ndk}"
API=29

TOOLS_VERSION=37.0.1
TOOLS_SHA=bf9647dd9cdfebf9540765c075c002b4a562bae911d226ef47be4db38a37cc03
PROTOBUF=21.12
BROTLI=1.1.0
LZ4=1.10.0
ZSTD=1.5.6
PCRE2=10.44

mkdir -p "$WORK/dl" "$WORK/src" "$WORK/build" "$OUT"
SYS="$WORK/target"
HOST="$WORK/host"

fetch() {  # url file
    [ -s "$WORK/dl/$2" ] || { curl -fL --retry 3 -o "$WORK/dl/$2.tmp" "$1" && mv "$WORK/dl/$2.tmp" "$WORK/dl/$2"; }
}
unpack() {  # file dir
    [ -d "$WORK/src/$2" ] || tar -C "$WORK/src" -xf "$WORK/dl/$1"
}

fetch "https://github.com/nmeum/android-tools/releases/download/$TOOLS_VERSION/android-tools-$TOOLS_VERSION.tar.xz" tools.tar.xz
fetch "https://github.com/protocolbuffers/protobuf/releases/download/v$PROTOBUF/protobuf-cpp-3.$PROTOBUF.tar.gz" protobuf.tar.gz
fetch "https://github.com/google/brotli/archive/refs/tags/v$BROTLI.tar.gz" brotli.tar.gz
fetch "https://github.com/lz4/lz4/releases/download/v$LZ4/lz4-$LZ4.tar.gz" lz4.tar.gz
fetch "https://github.com/facebook/zstd/releases/download/v$ZSTD/zstd-$ZSTD.tar.gz" zstd.tar.gz
fetch "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-$PCRE2/pcre2-$PCRE2.tar.gz" pcre2.tar.gz
(cd "$WORK/dl" && sha256sum -c "$HERE/platform_tools.sha256")

unpack protobuf.tar.gz "protobuf-3.$PROTOBUF"
unpack brotli.tar.gz "brotli-$BROTLI"
unpack lz4.tar.gz "lz4-$LZ4"
unpack zstd.tar.gz "zstd-$ZSTD"
unpack pcre2.tar.gz "pcre2-$PCRE2"
rm -rf "$WORK/src/android-tools-$TOOLS_VERSION"
unpack tools.tar.xz "android-tools-$TOOLS_VERSION"

CROSS=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake"
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static -DCMAKE_INSTALL_PREFIX="$SYS"
    -DCMAKE_FIND_ROOT_PATH="$SYS" -DBUILD_SHARED_LIBS=OFF)

dep() {  # name source-dir options...
    local name="$1" src="$2"
    shift 2
    [ -e "$WORK/build/$name.done" ] && return
    cmake -S "$src" -B "$WORK/build/$name" "${CROSS[@]}" "$@"
    cmake --build "$WORK/build/$name"
    cmake --install "$WORK/build/$name"
    touch "$WORK/build/$name.done"
}

if [ ! -x "$HOST/bin/protoc" ]; then
    cmake -S "$WORK/src/protobuf-3.$PROTOBUF" -B "$WORK/build/protobuf-host" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -Dprotobuf_BUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX="$HOST"
    cmake --build "$WORK/build/protobuf-host"
    cmake --install "$WORK/build/protobuf-host"
fi
dep protobuf "$WORK/src/protobuf-3.$PROTOBUF" -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_PROTOC_BINARIES=OFF
dep brotli "$WORK/src/brotli-$BROTLI" -DBROTLI_DISABLE_TESTS=ON
dep lz4 "$WORK/src/lz4-$LZ4/build/cmake" -DLZ4_BUILD_CLI=OFF -DLZ4_BUILD_LEGACY_LZ4C=OFF -DBUILD_STATIC_LIBS=ON
dep zstd "$WORK/src/zstd-$ZSTD/build/cmake" -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_TESTS=OFF
dep pcre2 "$WORK/src/pcre2-$PCRE2" -DPCRE2_BUILD_PCRE2GREP=OFF -DPCRE2_BUILD_TESTS=OFF

SRC="$WORK/src/android-tools-$TOOLS_VERSION"
for p in "$HERE"/patches/*.patch; do patch -d "$SRC" -p1 --no-backup-if-mismatch <"$p"; done

# libziparchive only needs this one macro from googletest.
mkdir -p "$SYS/include/gtest"
echo '#define FRIEND_TEST(suite, name) friend class suite##_##name##_Test' >"$SYS/include/gtest/gtest_prod.h"

export PKG_CONFIG_LIBDIR="$SYS/lib/pkgconfig:$SYS/share/pkgconfig" PKG_CONFIG_PATH=
rm -rf "$WORK/build/tools"
cmake -S "$SRC" -B "$WORK/build/tools" "${CROSS[@]}" -DCMAKE_EXE_LINKER_FLAGS="-Wl,-z,max-page-size=16384 -Wl,--gc-sections" \
    -DCMAKE_CXX_FLAGS="-I$SYS/include" -DANDROID_TOOLS_USE_BUNDLED_FMT=ON -DANDROID_TOOLS_USE_BUNDLED_LIBUSB=ON \
    -DProtobuf_DIR="$SYS/lib/cmake/protobuf" -DProtobuf_PROTOC_EXECUTABLE="$HOST/bin/protoc"
cmake --build "$WORK/build/tools" -- -k 0 adb fastboot make_f2fs libmke2fs.so

STRIP="$(ls "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip)"
B="$WORK/build/tools/vendor"
"$STRIP" -o "$OUT/libadb.so" "$B/adb"
"$STRIP" -o "$OUT/libfastboot.so" "$B/fastboot"
"$STRIP" -o "$OUT/libmake_f2fs.so" "$B/make_f2fs"
"$STRIP" -o "$OUT/libmke2fs.so" "$B/libmke2fs.so"
ls -l "$OUT"
