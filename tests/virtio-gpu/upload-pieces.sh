#!/bin/bash
# [TEST=unsent] upload-pieces.sh INCLUDE_DIR LIB_DIR VIRGL_DYLIB [-speed]: LIB_DIR has ANGLE, libepoxy and the Vulkan loader; INCLUDE_DIR has EGL/; VIRGL_SRC: virglrenderer source with its build folder, if its headers are not in INCLUDE_DIR
T=$(mktemp -d); trap 'rm -r "$T"' EXIT; cp "$3" "$T/libvirglrenderer.1.dylib"; for f in "$2"/*.dylib; do [ -e "$T/$(basename "$f")" ] || ln -s "$(cd "$2"; pwd)/$(basename "$f")" "$T/"; done
clang -O2 -Wall -I"$1" ${VIRGL_SRC:+-I"$VIRGL_SRC/src" -I"$VIRGL_SRC/build/src"} -o "$T/t" "$(dirname "$0")/${TEST:-upload-pieces}.c" "$T/libvirglrenderer.1.dylib" "$T/libEGL.dylib" -Wl,-rpath,"$T" || exit 2
DYLD_LIBRARY_PATH="$T" DYLD_FRAMEWORK_PATH="$2/../Frameworks" ANGLE_DEFAULT_PLATFORM=metal "$T/t" $4 $5
