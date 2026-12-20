#!/usr/bin/env bash
# Fetches everything the build needs that isn't in this repository:
#   - Box64, gl4es and ftlman at pinned commits, into src/, with patches/ applied
#   - ftlman's egui fork, into deps/egui-src/
#   - Debian's x86-64 libstdc++ and libgcc_s, into deps/x86_64-libs/
# A source folder that already exists is left alone. No game files are involved.
set -euo pipefail
source "$(dirname "$0")/env.sh"
cd "$FTLDROID_ROOT"
mkdir -p src deps

clone() {  # name repo rev
    local dir=src/$1
    if [ -d "$dir/.git" ]; then echo "src/$1 exists, leaving it"; return; fi
    git init -q "$dir"
    git -C "$dir" remote add origin "$2"
    git -C "$dir" fetch -q --depth 1 origin "$3"
    git -C "$dir" checkout -q FETCH_HEAD
    git -C "$dir" apply --whitespace=nowarn "$FTLDROID_ROOT/patches/$1.patch"
    echo "src/$1: $3 + patches/$1.patch"
}
clone box64  "$BOX64_REPO"  "$BOX64_REV"
clone gl4es  "$GL4ES_REPO"  "$GL4ES_REV"
clone ftlman "$FTLMAN_REPO" "$FTLMAN_REV"

egui=deps/egui-src/egui-$EGUI_REV
if [ ! -d "$egui" ]; then
    mkdir -p deps/egui-src
    curl -fsSL "https://github.com/afishhh/egui/archive/$EGUI_REV.tar.gz" | tar -xz -C deps/egui-src
fi

if [ ! -f deps/x86_64-libs/libstdc++.so.6 ] || [ ! -f deps/x86_64-libs/libgcc_s.so.1 ]; then
    mkdir -p deps/debian deps/x86_64-libs
    for entry in "${DEBIAN_LIBS[@]}"; do
        set -- $entry
        deb=deps/debian/$1
        if [ ! -f "$deb" ]; then
            curl -fsSL -o "$deb" "https://deb.debian.org/debian/pool/main/g/gcc-14/$1" ||
            curl -fsSL -o "$deb" "https://snapshot.debian.org/archive/debian/20250601T000000Z/pool/main/g/gcc-14/$1"
        fi
        echo "$2  $deb" | sha256sum -c -
        tmp=$(mktemp -d)
        (cd "$tmp" && ar x "$FTLDROID_ROOT/$deb" && tar -xf data.tar.*)
        find "$tmp" -name 'libstdc++.so.6.*' -exec cp {} deps/x86_64-libs/libstdc++.so.6 \;
        find "$tmp" -name 'libgcc_s.so.1' -exec cp {} deps/x86_64-libs/libgcc_s.so.1 \;
        rm -rf "$tmp"
    done
fi
ls -la deps/x86_64-libs
