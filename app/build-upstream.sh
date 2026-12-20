#!/usr/bin/env bash
# Builds Box64 (as libbox64.so, for in-process use) and gl4es for Android ARM64
# from src/ (see app/fetch-sources.sh). Output: build/box64-shared/libbox64.so
# and src/gl4es/lib/libgl4es.so; app/build-native.sh copies them into the app.
set -euo pipefail
source "$(dirname "$0")/env.sh"
cd "$FTLDROID_ROOT"
CMAKE=${CMAKE:-cmake}
TOOLCHAIN=$(native_path "$FTLDROID_NDK/build/cmake/android.toolchain.cmake")
common=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29)

"$CMAKE" -S src/box64 -B build/box64-shared "${common[@]}" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DANDROID=1 -DARM_DYNAREC=ON -DBOX64_ANDROID_SHARED=ON
"$CMAKE" --build build/box64-shared --target box64android

"$CMAKE" -S src/gl4es -B build/gl4es "${common[@]}" -DCMAKE_BUILD_TYPE=Release
"$CMAKE" --build build/gl4es

ls -la build/box64-shared/libbox64.so src/gl4es/lib/libgl4es.so
