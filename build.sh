#!/usr/bin/env bash
#
# Cross compile ets2_radio_mod.dll (32 bit Windows / PE32) from Linux or MSYS2.
#
#   Linux : sudo apt install g++-mingw-w64-i686-win32   (i686-w64-mingw32-g++)
#   MSYS2 : pacman -S mingw-w64-i686-gcc                (run from an MSYS2 shell)
#
# Usage: ./build.sh [clean]
#
set -euo pipefail

cd "$(dirname "$0")"

TARGET_NAME="ets2_radio_mod.dll"
OUT_DIR="build"
OBJ_DIR="$OUT_DIR/obj"

# ---------------------------------------------------------------------------
# Locate a 32 bit MinGW-w64 compiler
# ---------------------------------------------------------------------------
find_cxx() {
    if [[ -n "${CXX:-}" ]]; then
        echo "$CXX"
        return
    fi
    for candidate in i686-w64-mingw32-g++ mingw32-g++ g++ clang++; do
        if command -v "$candidate" >/dev/null 2>&1; then
            echo "$candidate"
            return
        fi
    done
    echo ""
}

CXX="$(find_cxx)"
if [[ -z "$CXX" ]]; then
    echo "error: no C++ compiler found." >&2
    echo "       install g++-mingw-w64-i686-win32 or mingw-w64-i686-gcc." >&2
    exit 1
fi

MACHINE="$("$CXX" -dumpmachine 2>/dev/null || echo unknown)"
if [[ "$MACHINE" != i?86-* && "$MACHINE" != i686-* ]]; then
    echo "error: '$CXX' targets '$MACHINE', not a 32 bit i686 target." >&2
    echo "       ETS2 1.3.0 needs a win32/x86 DLL - use i686-w64-mingw32-g++." >&2
    exit 1
fi

if [[ "${1:-}" == "clean" ]]; then
    rm -rf "$OUT_DIR"
    echo "cleaned $OUT_DIR"
    exit 0
fi

mkdir -p "$OBJ_DIR"

# ---------------------------------------------------------------------------
# Compile + link
# ---------------------------------------------------------------------------
CXXFLAGS=(
    -std=c++17
    -O2
    -Wall
    -Wextra
    -Wno-unknown-pragmas
    -fno-strict-aliasing
    -DNDEBUG
    -DWIN32_LEAN_AND_MEAN
    -DNOMINMAX
    -D_WIN32_WINNT=0x0600
    -Iinclude
)

LDFLAGS=(
    -shared
    -static
    -static-libgcc
    -static-libstdc++
    -Wl,--kill-at          # export plain "scs_telemetry_init" instead of "scs_telemetry_init@8"
    -Wl,--nxcompat
    -Wl,--dynamicbase
)

LIBS=(
    -ld3d9
    -ldsound
    -ldxguid
    -lwinmm
    -lole32
    -luuid
    -lshell32
    -luser32
    -lgdi32
    -ladvapi32
)

echo "compiler : $CXX ($MACHINE)"
echo "building : $TARGET_NAME"

"$CXX" "${CXXFLAGS[@]}" -c src/plugin.cpp -o "$OBJ_DIR/plugin.o"
"$CXX" "${LDFLAGS[@]}" "$OBJ_DIR/plugin.o" -o "$OUT_DIR/$TARGET_NAME" "${LIBS[@]}"

# ---------------------------------------------------------------------------
# Verify the artefact really is a 32 bit PE DLL
# ---------------------------------------------------------------------------
echo
if command -v file >/dev/null 2>&1; then
    file "$OUT_DIR/$TARGET_NAME"
fi

if command -v i686-w64-mingw32-objdump >/dev/null 2>&1; then
    i686-w64-mingw32-objdump -p "$OUT_DIR/$TARGET_NAME" | grep -E "Magic|scs_telemetry_(init|shutdown)"
elif command -v objdump >/dev/null 2>&1; then
    objdump -p "$OUT_DIR/$TARGET_NAME" | grep -E "Magic|scs_telemetry_(init|shutdown)"
fi

echo
echo "done: $OUT_DIR/$TARGET_NAME"
echo "copy it next to the game's executable (or into bin/win_x86/plugins/)"
