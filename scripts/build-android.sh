#!/usr/bin/env bash
# Build the AArchX translation core (the modules that do not need macOS) as a
# shared library for Android arm64.
#
#   scripts/build-android.sh <android-ndk-root> <out-dir>
#
# The macOS-only modules (dyld, syscall, bridge, objc bridge, translation cache)
# are left out; src/android_stubs.c supplies weak stubs so the core links.
set -euo pipefail

NDK=${1:?usage: build-android.sh <android-ndk-root> <out-dir>}
OUT=${2:?usage: build-android.sh <android-ndk-root> <out-dir>}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang"
[ -x "$CC" ] || { echo "no NDK compiler at $CC" >&2; exit 1; }
mkdir -p "$OUT/obj"

FLAGS="-target aarch64-linux-android24 -march=armv8.1-a -fPIC -O2 -Iinclude"

SRCS="decode a64emit flags flags_live interp interp_sse interp_ext x87 jit mem cpu loader tcache vm globals stack abi android_stubs android_syscall android_run android_bridge android_imports android_objc android_objc_enc android_dylib"
for f in $SRCS; do
    "$CC" $FLAGS -c "src/$f.c" -o "$OUT/obj/$f.o"
done

# leaf.s is Mach-O assembler syntax; convert it to ELF first.
python3 tools/macho2elf.py src/leaf.s "$OUT/leaf_elf.s"
"$CC" $FLAGS -c "$OUT/leaf_elf.s" -o "$OUT/obj/leaf.o"
python3 tools/macho2elf.py src/abicall.s "$OUT/abicall_elf.s"
"$CC" $FLAGS -c "$OUT/abicall_elf.s" -o "$OUT/obj/abicall.o"

"$CC" -shared -o "$OUT/libocerz.so" "$OUT/obj"/*.o -Wl,--allow-shlib-undefined -lm

echo "built $OUT/libocerz.so"
ls -l "$OUT/libocerz.so"
