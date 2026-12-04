#!/usr/bin/env bash
# Builds the two packages of Resona for handhelds (a program of its own, next to Kerf):
#
#   dist/Resona-handheld-<version>-windows-x64.zip         resona.exe + SDL2.dll + notes
#   dist/Resona-handheld-<version>-portmaster-aarch64.zip  Resona.sh + resona/ for PortMaster (RG35XX H ...)
#
# Works like build-release.sh (Kerf's packages, which this script does not touch): Linux or WSL,
# bash, python3 and Zig as the compiler for both targets; for Windows also the SDL2 MinGW package.
#
#   SDL2_WIN=/path/to/SDL2-2.30.11/x86_64-w64-mingw32 bash handheld/tools/build-resona-release.sh
#
# Environment variables: ZIG, SDL2_WIN, SDL2_INCLUDE, TARGETS ("windows portmaster"), OUT, JOBS,
# with the meaning they have in build-release.sh; COMPILE_ONLY=1 builds the programs into OUT and packs nothing.
#
# The handheld program is linked against a stand-in for libSDL2 that exists only at link time; on
# the device the firmware's own SDL2 is used.

set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HANDHELD="$(cd "$HERE/.." && pwd)"
ROOT="$(cd "$HANDHELD/.." && pwd)"

ZIG="${ZIG:-zig}"
TARGETS="${TARGETS:-windows portmaster}"
OUT="${OUT:-$HANDHELD/dist}"
JOBS="${JOBS:-4}"
SDL2_WIN="${SDL2_WIN:-}"
SDL2_INCLUDE="${SDL2_INCLUDE:-${SDL2_WIN:+$SDL2_WIN/include/SDL2}}"
COMPILE_ONLY="${COMPILE_ONLY:-0}"

die() { echo "build-resona-release: $*" >&2; exit 1; }

VERSION="$(sed -n 's/.*kResonaVersion = "\([0-9][0-9.]*\)".*/\1/p' "$HANDHELD/src/resona/version.h" | head -n1)"
[ -n "$VERSION" ] || die "cannot read the version from handheld/src/resona/version.h"

command -v python3 >/dev/null || die "python3 is needed"
$ZIG version >/dev/null 2>&1 || die "Zig not found (ZIG='$ZIG'). Install it or run: pip install ziglang; ZIG='python3 -m ziglang' $0"
[ -n "$SDL2_INCLUDE" ] && [ -f "$SDL2_INCLUDE/SDL.h" ] || die "SDL.h not found: set SDL2_WIN (MinGW package) or SDL2_INCLUDE"

for t in $TARGETS; do
    case "$t" in
        windows)
            [ -f "$SDL2_WIN/lib/libSDL2.dll.a" ] && [ -f "$SDL2_WIN/bin/SDL2.dll" ] \
                || die "SDL2_WIN must be the x86_64-w64-mingw32 folder of the SDL2 MinGW package"
            ;;
        portmaster) ;;
        *) die "unknown target '$t' (use: windows, portmaster)" ;;
    esac
done

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$OUT"

# Resona's own code, and the parts of Kerf it reuses (put in an archive, so only what is used is linked).
mapfile -t RESONA < <(cd "$ROOT" && ls core/src/resona/*.cpp handheld/src/resona/*.cpp | grep -v '/resona_headless\.cpp$')
mapfile -t KERF < <(cd "$ROOT" && ls core/src/*.cpp handheld/src/*.cpp | grep -v -E '/(main|main_headless|midi_input)\.cpp$')

compile_one() {   # compile_one <source relative to ROOT>   (uses ZIG TARGET FLAGS OBJDIR ROOT)
    local src="$1"
    local obj="$OBJDIR/$(echo "$src" | tr '/' '_').o"
    ( cd "$ROOT" && $ZIG c++ -target "$TARGET" $FLAGS -c "$src" -o "$obj" )
}
export -f compile_one

build_objects() {  # build_objects <zig target> <objdir> <flags>: every source of RESONA and KERF
    export TARGET="$1" OBJDIR="$2" FLAGS="$3" ROOT ZIG
    mkdir -p "$OBJDIR"
    printf '%s\n' "${RESONA[@]}" "${KERF[@]}" | xargs -P "$JOBS" -I{} bash -c 'compile_one "$@"' _ {}
    echo "   $(( ${#RESONA[@]} + ${#KERF[@]} )) sources compiled"
}

objects_of() {     # objects_of <objdir> <sources...>
    local dir="$1" f
    shift
    for f in "$@"; do echo "$dir/$(echo "$f" | tr '/' '_').o"; done
}

kerf_archive() {   # kerf_archive <objdir>: libkerf.a of Kerf's objects, printed
    # shellcheck disable=SC2046
    $ZIG ar rcs "$1/libkerf.a" $(objects_of "$1" "${KERF[@]}")
    echo "$1/libkerf.a"
}

COMMON_FLAGS="-std=c++20 -O2 -DNDEBUG -Wall -Wextra -Icore/src -Ihandheld/src -Ithird_party -I$SDL2_INCLUDE"

# ------------------------------------------------------------------------------------ packing

mkzip() {          # mkzip <zip file> <manifest>: lines of  <mode in octal> TAB <source> TAB <name in the zip>
    python3 - "$1" "$2" <<'PY'
import sys, zipfile, os, time
zip_path, manifest = sys.argv[1], sys.argv[2]
epoch = int(os.environ.get("SOURCE_DATE_EPOCH", time.time()))
stamp = time.gmtime(epoch)[:6]
with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for line in open(manifest, encoding="utf-8").read().splitlines():
        if not line.strip():
            continue
        mode, src, name = line.split("\t")
        info = zipfile.ZipInfo(name, stamp)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.create_system = 3
        info.external_attr = (int(mode, 8) | (0o100000)) << 16
        with open(src, "rb") as f:
            z.writestr(info, f.read())
PY
}

text() {           # text <in> <out> <unix|windows>
    python3 - "$1" "$2" "$3" <<'PY'
import sys
src, dst, kind = sys.argv[1:4]
data = open(src, "rb").read().decode("utf-8-sig").replace("\r\n", "\n")
if kind == "windows":
    data = "﻿" + data.replace("\n", "\r\n")
open(dst, "wb").write(data.encode("utf-8"))
PY
}

licenses_into() {  # licenses_into <dir> <unix|windows>
    mkdir -p "$1"
    local f
    for f in "$ROOT"/third_party/licenses/*.txt; do text "$f" "$1/$(basename "$f")" "$2"; done
    [ -f "$ROOT/LICENSE" ] && text "$ROOT/LICENSE" "$1/LICENSE.txt" "$2"
    return 0
}

# --------------------------------------------------------------------------------------- Windows

build_windows() {
    echo "== Windows x64"
    local obj="$WORK/win-obj" pkg="$WORK/win-pkg"
    build_objects x86_64-windows-gnu "$obj" "$COMMON_FLAGS"
    local lib; lib="$(kerf_archive "$obj")"

    mkdir -p "$pkg"
    # shellcheck disable=SC2046
    $ZIG c++ -target x86_64-windows-gnu $(objects_of "$obj" "${RESONA[@]}") "$lib" -o "$pkg/resona.exe" \
        "$SDL2_WIN/lib/libSDL2.dll.a" -lwinmm -lshell32 -Wl,--subsystem,windows -s
    cp "$SDL2_WIN/bin/SDL2.dll" "$pkg/SDL2.dll"
    if [ "$COMPILE_ONLY" = 1 ]; then cp "$pkg/resona.exe" "$pkg/SDL2.dll" "$OUT/"; echo "   -> $OUT/resona.exe"; return; fi
    text "$HANDHELD/RESONA.md" "$pkg/RESONA.md" windows
    licenses_into "$pkg/licenses" windows

    local top="Resona-handheld-$VERSION-windows-x64"
    local manifest="$WORK/win.manifest" f
    : > "$manifest"
    for f in resona.exe SDL2.dll RESONA.md; do printf '644\t%s\t%s\n' "$pkg/$f" "$top/$f" >> "$manifest"; done
    for f in "$pkg"/licenses/*; do printf '644\t%s\t%s\n' "$f" "$top/licenses/$(basename "$f")" >> "$manifest"; done
    mkzip "$OUT/$top.zip" "$manifest"
    echo "   -> $OUT/$top.zip"
}

# ------------------------------------------------------------------------------------ PortMaster

sdl_symbols() {    # the SDL functions the objects call (undefined SDL_* symbols of 64-bit ELF objects)
    python3 - "$@" <<'PY'
import struct, sys
names = set()
for path in sys.argv[1:]:
    d = open(path, "rb").read()
    if d[:7] == b"!<arch>":
        continue
    assert d[:4] == b"\x7fELF" and d[4] == 2, path + ": not a 64-bit ELF object"
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x3A)
    sections = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)]
    for (name, typ, flags, addr, off, size, link, info, align, entsize) in sections:
        if typ != 2:
            continue
        stroff = sections[link][4]
        for i in range(size // 24):
            st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", d, off + i * 24)
            if st_shndx == 0 and st_name:
                end = d.index(b"\0", stroff + st_name)
                sym = d[stroff + st_name:end].decode()
                if sym.startswith("SDL_"):
                    names.add(sym)
print("\n".join(sorted(names)))
PY
}

build_portmaster() {
    echo "== PortMaster aarch64"
    local target="aarch64-linux-gnu.2.17"          # old glibc: runs on every firmware
    local obj="$WORK/arm-obj" pkg="$WORK/pm-pkg"
    build_objects "$target" "$obj" "$COMMON_FLAGS -mcpu=cortex_a53 -DSDL_DISABLE_IMMINTRIN_H"
    local lib; lib="$(kerf_archive "$obj")"

    mkdir -p "$pkg/resona"
    # shellcheck disable=SC2046
    sdl_symbols $(objects_of "$obj" "${RESONA[@]}" "${KERF[@]}") > "$WORK/sdl-symbols.txt"
    { echo "/* link-time stand-in for libSDL2, not shipped */"
      while read -r s; do echo "void $s(void) {}"; done < "$WORK/sdl-symbols.txt"; } > "$WORK/sdl_stub.c"
    $ZIG cc -target "$target" -shared -fPIC -Wl,-soname,libSDL2-2.0.so.0 "$WORK/sdl_stub.c" -o "$WORK/libSDL2-2.0.so.0"

    # shellcheck disable=SC2046
    $ZIG c++ -target "$target" -mcpu=cortex_a53 $(objects_of "$obj" "${RESONA[@]}") "$lib" -o "$pkg/resona/resona.aarch64" \
        -L"$WORK" -l:libSDL2-2.0.so.0 -lpthread -s
    # the bench, for the device checklist (prints the share of one core the engine takes)
    ( cd "$ROOT" && $ZIG c++ -target "$target" $COMMON_FLAGS -mcpu=cortex_a53 core/tools/resona_bench.cpp core/src/resona/*.cpp \
        -o "$pkg/resona/resona_bench.aarch64" -s )
    if [ "$COMPILE_ONLY" = 1 ]; then cp "$pkg"/resona/*.aarch64 "$OUT/"; echo "   -> $OUT/resona.aarch64"; return; fi

    text "$HANDHELD/portmaster/Resona.sh" "$pkg/Resona.sh" unix
    text "$HANDHELD/portmaster/resona/update.sh" "$pkg/resona/update.sh" unix
    local f
    for f in port.json gameinfo.xml README.md; do text "$HANDHELD/portmaster/resona/$f" "$pkg/resona/$f" unix; done
    cp "$HANDHELD/portmaster/resona/screenshot.png" "$pkg/resona/screenshot.png"
    licenses_into "$pkg/resona/licenses" unix

    local name="Resona-handheld-$VERSION-portmaster-aarch64"
    local manifest="$WORK/pm.manifest"
    : > "$manifest"
    printf '755\t%s\t%s\n' "$pkg/Resona.sh" "Resona.sh" >> "$manifest"
    printf '755\t%s\t%s\n' "$pkg/resona/resona.aarch64" "resona/resona.aarch64" >> "$manifest"
    printf '755\t%s\t%s\n' "$pkg/resona/resona_bench.aarch64" "resona/resona_bench.aarch64" >> "$manifest"
    printf '755\t%s\t%s\n' "$pkg/resona/update.sh" "resona/update.sh" >> "$manifest"
    for f in port.json gameinfo.xml README.md screenshot.png; do printf '644\t%s\t%s\n' "$pkg/resona/$f" "resona/$f" >> "$manifest"; done
    for f in "$pkg"/resona/licenses/*; do printf '644\t%s\t%s\n' "$f" "resona/licenses/$(basename "$f")" >> "$manifest"; done
    mkzip "$OUT/$name.zip" "$manifest"
    echo "   -> $OUT/$name.zip"
}

for t in $TARGETS; do
    case "$t" in
        windows) build_windows ;;
        portmaster) build_portmaster ;;
    esac
done

[ "$COMPILE_ONLY" = 1 ] && exit 0
( cd "$OUT" && sha256sum Resona-handheld-"$VERSION"-*.zip > SHA256SUMS-resona-"$VERSION".txt && cat SHA256SUMS-resona-"$VERSION".txt )
