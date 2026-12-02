#!/usr/bin/env bash
# Builds the Android native libraries (resolvers + libmpv wrapper).
#
# Requires:
#   - Android NDK 27.x     (ANDROID_NDK or ~/Android/Sdk/ndk/<version>)
#   - libmpv for Android   (MPV_ANDROID_LIBS or ~/Android/mpv)
#     The directory must contain include/mpv/client.h and lib/arm64-v8a/*.so
#     extracted from an mpv-android release APK.
#
# Output: build/android/arm64-v8a/libnicomusic.so
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
API="${ANDROID_API:-26}"
ABI="${ANDROID_ABI:-arm64-v8a}"

NDK="${ANDROID_NDK:-}"
if [ -z "$NDK" ]; then
  NDK="$(ls -d "$HOME"/Android/Sdk/ndk/*/ 2>/dev/null | sort -V | tail -1)"
  NDK="${NDK%/}"
fi
[ -d "$NDK" ] || { echo "找不到 Android NDK，请设置 ANDROID_NDK" >&2; exit 1; }

MPV="${MPV_ANDROID_LIBS:-$HOME/Android/mpv}"
[ -f "$MPV/include/mpv/client.h" ] || { echo "找不到 mpv/client.h（$MPV）" >&2; exit 1; }

case "$ABI" in
  arm64-v8a) TARGET=aarch64-linux-android ;;
  armeabi-v7a) TARGET=armv7a-linux-androideabi ;;
  x86_64) TARGET=x86_64-linux-android ;;
  *) echo "不支持的 ABI: $ABI" >&2; exit 1 ;;
esac

CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/${TARGET}${API}-clang++"
[ -x "$CXX" ] || { echo "找不到编译器 $CXX" >&2; exit 1; }

OUT="$ROOT/build/android/$ABI"
mkdir -p "$OUT/obj"

FLAGS=(-std=c++17 -O2 -fPIC -Wall -Wextra -fvisibility=hidden
       -DNICOMUSIC_RESOLVER_AS_LIBRARY
       -I"$ROOT/src/resolvers" -I"$ROOT/src/audio" -I"$MPV/include")

SOURCES=(
  "$ROOT/src/audio/equalizer.cpp"
  "$ROOT/src/resolvers/netease.cpp"
  "$ROOT/src/resolvers/qqmusic.cpp"
  "$ROOT/src/resolvers/fivesing.cpp"
  "$ROOT/src/resolvers/bilibili.cpp"
  "$ROOT/src/resolvers/common_android.cpp"
  "$ROOT/src/resolvers/http_android.cpp"
  "$ROOT/src/android/native_entry.cpp"
  "$ROOT/src/android/resolver_jni.cpp"
  "$ROOT/src/android/mpv_jni.cpp"
  "$ROOT/src/android/equalizer_jni.cpp"
)

for src in "${SOURCES[@]}"; do
  obj="$OUT/obj/$(basename "${src%.cpp}").o"
  echo "编译 $(basename "$src")"
  "$CXX" "${FLAGS[@]}" -c "$src" -o "$obj"
done

echo "链接 libnicomusic.so"
"$CXX" -shared -o "$OUT/libnicomusic.so" "$OUT"/obj/*.o \
  -L"$MPV/lib/$ABI" -lmpv -llog

echo "完成：$OUT/libnicomusic.so"
readelf -d "$OUT/libnicomusic.so" | grep NEEDED || true
