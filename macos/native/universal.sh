#!/bin/bash
# Build only the compute library and its local test hosts. No game required.
set -euo pipefail
if [[ $# -gt 1 ]]; then
    echo "usage: bash macos/native/universal.sh [build-directory]" >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/../.." && pwd -P)
build=${1:-"$root/build/macos-compute"}
mkdir -p "$build"
build=$(cd "$build" && pwd -P)
name=libhoi4_compute.dylib

for cpu in arm64 x86_64; do
    dir="$build/$cpu"
    cmake -G "Unix Makefiles" -S "$root" -B "$dir" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_ARCHITECTURES="$cpu" -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DBUILD_TESTING=ON
    cmake --build "$dir" --parallel --target test_compute_host test_compute_scenarios test_compute_capacity
    ctest --test-dir "$dir" --output-on-failure --no-tests=error -R '^native_(host|scenarios|capacity)$'
done

# Publish only after both processes have loaded the same combined file.
tmp=$(mktemp -d "$build/.universal.XXXXXX")
trap 'rm -f "$tmp/$name" && rmdir "$tmp"' EXIT
/usr/bin/lipo -create "$build/arm64/macos/$name" "$build/x86_64/macos/$name" -output "$tmp/$name"
/usr/bin/lipo "$tmp/$name" -verify_arch arm64 x86_64
/usr/bin/codesign --force --sign - --timestamp=none "$tmp/$name"
/usr/bin/codesign --verify --strict --all-architectures "$tmp/$name"
for cpu in arm64 x86_64; do
    exports=$(/usr/bin/nm -arch "$cpu" -gUj "$tmp/$name")
    if [[ $exports != _hpa_get_api ]]; then
        echo "Unexpected $cpu ABI exports" >&2
        exit 1
    fi
    "$build/$cpu/macos/test_compute_host" "$tmp/$name"
done
mv -f "$tmp/$name" "$build/$name"
echo "Verified local library: $build/$name"
