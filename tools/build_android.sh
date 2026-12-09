#!/bin/bash
# Builds the Android app (arm64, Android 10+): release/PvZ_Mixed_Bag_Android_<version>.apk
#   tools/build_android.sh "Beta 2.5.3" 28
# No Gradle: the SDK's own tools (aapt2, javac, d8, zipalign, apksigner) put together the manifest and Java in
# android/, SDL2's Java glue, the port's pictures (gamedata/wide -> assets/wide) and the native libraries:
#   libSDL2.so  SDL 2.32.10 from source (~/sixtyfour/toolchain), its own CMake with the NDK's toolchain file
#   libmain.so  the game (recomp: make TARGET=android), NDK r27d mounted from its dmg in ~/sixtyfour/toolchain
# It is signed with android/release.keystore (made on the first run; keep it: updates must carry the same key; its
# password is in android/keystore.pass). Never publish either file.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${1:?version name, e.g. \"Beta 2.5.3\"}"
CODE="${2:?version code (a whole number that grows with every release)}"
PROFILE="${PVZ_RECOMP_PROFILE:-mixed-bag}"
case "$(uname -s)" in
    Linux) DEFAULT_ANDROID_SDK="$HOME/Android/Sdk" ;;
    Darwin) DEFAULT_ANDROID_SDK="$HOME/Library/Android/sdk" ;;
    *) DEFAULT_ANDROID_SDK="$HOME/Android/Sdk" ;;
esac
SDK="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$DEFAULT_ANDROID_SDK}}"
BT="$SDK/build-tools/34.0.0"
JAR="$SDK/platforms/android-34/android.jar"
case "$(uname -s)" in
    Linux) DEFAULT_NDK_HOST_TAG=linux-x86_64 ;;
    Darwin) DEFAULT_NDK_HOST_TAG=darwin-x86_64 ;;
    *) echo "Unsupported build host: $(uname -s). Set NDK_HOST_TAG explicitly." >&2; exit 1 ;;
esac
NDK_HOST_TAG="${NDK_HOST_TAG:-$DEFAULT_NDK_HOST_TAG}"
TC="${TOOLCHAIN:-$HOME/sixtyfour/toolchain}"  # (TOOLCHAIN=... for another folder)
MNT=/tmp/pvz-ndk-r27d
NDK="${ANDROID_NDK_HOME:-$MNT/AndroidNDK13750724.app/Contents/NDK}"
NDKBIN="$NDK/toolchains/llvm/prebuilt/$NDK_HOST_TAG/bin"
SDLSRC="$TC/SDL2-2.32.10"
B="$ROOT/recomp/build/android"
W="$B/apk"

if [ ! -d "$NDK" ]; then
    if [ "$NDK_HOST_TAG" = "darwin-x86_64" ] && command -v hdiutil >/dev/null 2>&1; then
        mkdir -p "$MNT"
        hdiutil attach -nobrowse -readonly -mountpoint "$MNT" "$TC/android-ndk-r27d-darwin.dmg" >/dev/null
    else
        echo "Android NDK not found. Set ANDROID_NDK_HOME to an installed NDK r27d directory." >&2
        exit 1
    fi
fi
[ -x "$NDKBIN/aarch64-linux-android29-clang" ] || { echo "NDK host tools not found: $NDKBIN" >&2; exit 1; }
[ -f "$JAR" ] || { echo "Android SDK platform 34 not found: $JAR" >&2; exit 1; }

# SDL2
if [ ! -f "$B/sdl/libSDL2.so" ]; then
    cmake -G Ninja -S "$SDLSRC" -B "$B/sdl/cmake" -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=ON -DSDL_STATIC=OFF \
        -DSDL_TEST=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_C_FLAGS="-ffile-prefix-map=$SDLSRC=SDL2" \
        -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$SDLSRC=SDL2" >/dev/null
    cmake --build "$B/sdl/cmake" -j8 >/dev/null
    cp "$B/sdl/cmake/libSDL2.so" "$B/sdl/libSDL2.so"
fi

# the game (generated C must first be produced from the user's patched Mixed Bag executable)
case "$PROFILE" in
    mixed-bag) ;;
    *) echo "This branch builds Mixed Bag. Set PVZ_RECOMP_PROFILE=mixed-bag." >&2; exit 1 ;;
esac
if [ ! -f "$ROOT/recomp/gen/dispatch.c" ]; then
    echo "Generated game code is missing. First run: make -C $ROOT/recomp gen PROFILE=mixed-bag GAME_EXE=../analysis/mixed_bag_game.exe" >&2
    exit 1
fi
make -C "$ROOT/recomp" TARGET=android PROFILE="$PROFILE" NDK="$NDK" NDK_HOST_TAG="$NDK_HOST_TAG" SDL2_SRC="$SDLSRC" -j8
[ -f "$B/libmain.so" ] || { echo "no libmain.so"; exit 1; }

# the signing key (once)
if [ ! -f "$ROOT/android/release.keystore" ]; then
    head -c 24 /dev/urandom | base64 | tr -d '/+=' > "$ROOT/android/keystore.pass"
    keytool -genkeypair -keystore "$ROOT/android/release.keystore" -alias pvzdlc -keyalg RSA -keysize 2048 \
        -validity 20000 -storepass "$(cat "$ROOT/android/keystore.pass")" -keypass "$(cat "$ROOT/android/keystore.pass")" \
        -dname "CN=aks796" >/dev/null 2>&1
fi

rm -rf "$W"
mkdir -p "$W/resin" "$W/gen" "$W/classes" "$W/dex" "$W/assets" "$W/native/lib/arm64-v8a"
# the dedicated Mixed Bag Android launcher icon at each density
for d in mdpi:48 hdpi:72 xhdpi:96 xxhdpi:144 xxxhdpi:192; do
    mkdir -p "$W/resin/mipmap-${d%%:*}"
    size="${d##*:}x${d##*:}"
    output="$W/resin/mipmap-${d%%:*}/ic_launcher.png"
    if command -v magick >/dev/null 2>&1; then
        magick "$ROOT/icons/mixed-bag-android.jpg" -resize "$size" "$output"
    elif command -v convert >/dev/null 2>&1; then
        convert "$ROOT/icons/mixed-bag-android.jpg" -resize "$size" "$output"
    else
        echo "ImageMagick is required (magick or convert command)." >&2
        exit 1
    fi
done
if [ -d "$ROOT/gamedata/wide" ]; then
    rsync -a --exclude .DS_Store --exclude '*.off' "$ROOT/gamedata/wide/" "$W/assets/wide/"
else
    echo "Optional wide-art directory is absent; packaging without bundled wide-art assets."
fi

"$BT/aapt2" compile --dir "$W/resin" -o "$W/res.zip"
"$BT/aapt2" link -I "$JAR" --manifest "$ROOT/android/AndroidManifest.xml" -o "$W/base.apk" --java "$W/gen" \
    --min-sdk-version 29 --target-sdk-version 34 --version-code "$CODE" --version-name "$VERSION" -A "$W/assets" "$W/res.zip"
find "$SDLSRC/android-project/app/src/main/java" "$ROOT/android/java" "$W/gen" -name '*.java' > "$W/sources.txt"
javac --release 8 -encoding UTF-8 -nowarn -cp "$JAR" -d "$W/classes" @"$W/sources.txt"
"$BT/d8" --release --min-api 29 --lib "$JAR" --output "$W/dex" $(find "$W/classes" -name '*.class')

cp "$W/base.apk" "$W/unsigned.apk"
(cd "$W/dex" && zip -q "$W/unsigned.apk" classes.dex)
"$NDKBIN/llvm-strip" --strip-debug -o "$W/native/lib/arm64-v8a/libSDL2.so" "$B/sdl/libSDL2.so"
"$NDKBIN/llvm-strip" --strip-debug -o "$W/native/lib/arm64-v8a/libmain.so" "$B/libmain.so"
# (no build machine paths in what ships: SDL's asserts name their files, debug info its folders)
if strings -a "$W/native/lib/arm64-v8a/"*.so | grep -q "$HOME"; then echo "a library names $HOME"; exit 1; fi
(cd "$W/native" && zip -q -r "$W/unsigned.apk" lib)
"$BT/zipalign" -p -f 4 "$W/unsigned.apk" "$W/aligned.apk"
OUT="$ROOT/release/PvZ_Mixed_Bag_Android_$(echo "$VERSION" | tr -d ' ').apk"
"$BT/apksigner" sign --v4-signing-enabled false --ks "$ROOT/android/release.keystore" --ks-pass "file:$ROOT/android/keystore.pass" --out "$OUT" "$W/aligned.apk"
"$BT/apksigner" verify "$OUT"
ls -la "$OUT"
