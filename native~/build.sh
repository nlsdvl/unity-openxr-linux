#!/usr/bin/env bash
# Builds libUnityOpenXRLinux.so (OpenXR loader linked in statically) and copies it into Runtime/Plugins/Linux/x86_64.
#
#   native~/build.sh [--debug] [--sdk <OpenXR-SDK-Source build dir>]
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="$HERE/../Runtime/Plugins/Linux/x86_64"
TYPE=Release SDK=""
while [ $# -gt 0 ]; do
    case "$1" in
        --debug) TYPE=Debug; shift ;;
        --sdk) SDK="$2"; shift 2 ;;
        *) echo "build.sh: unknown option: $1" >&2; exit 1 ;;
    esac
done
args=(-S "$HERE" -B "$HERE/build/$TYPE" -DCMAKE_BUILD_TYPE="$TYPE")
[ -n "$SDK" ] && args+=(-DOPENXR_SDK_BUILD="$SDK")
cmake "${args[@]}" >/dev/null
cmake --build "$HERE/build/$TYPE" -j"$(nproc)"
mkdir -p "$OUT"
cp "$HERE/build/$TYPE/libUnityOpenXRLinux.so" "$OUT/"
echo "build.sh: $OUT/libUnityOpenXRLinux.so ($TYPE)"
