#!/usr/bin/env bash
# Build the native plugin DLL. Usage: ./build.sh
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")" && pwd)"
cc="${CC_WINDOWS:-x86_64-w64-mingw32-gcc}"
cxx="${CXX_WINDOWS:-x86_64-w64-mingw32-g++}"
mh="$root/third_party/minhook"
out="$root/build"
obj="$out/obj"
mkdir -p "$obj/mh"
rm -f "$obj"/*.o "$obj/mh"/*.o
for src in buffer hook trampoline hde/hde64; do
    "$cc" -O2 -c "$mh/src/$src.c" -I "$mh/include" -I "$mh/src" -o "$obj/mh/${src##*/}.o"
done
"$cxx" -std=c++17 -O2 -Wall -Wextra -Werror -Wno-cast-function-type \
    -D_WIN32_WINNT=0x0601 -I "$root/src" -I "$mh/include" \
    -c "$root/src/plugin.cpp" -o "$obj/plugin.o"
"$cxx" -static -static-libgcc -static-libstdc++ -shared \
    "$obj/plugin.o" "$obj/mh/"*.o -o "$out/PawsPlayerProfile.dll"
printf 'Built %s\n' "$out/PawsPlayerProfile.dll"
