#!/bin/bash
# Build the opt-in components and exercise them with local hosts only.
set -euo pipefail
if [[ $# -gt 1 ]]; then
    echo "usage: bash macos/native/universal.sh [build-directory]" >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/../.." && pwd -P)
build=${1:-"$root/build/macos-compute"}
mkdir -p "$build"
build=$(cd "$build" && pwd -P)
compute=libhoi4_compute.dylib
adapter=libhoi4_air_adapter.dylib
snapshot=libmac_air_snapshot.a

for cpu in arm64 x86_64; do
    dir="$build/$cpu"
    cmake -G "Unix Makefiles" -S "$root" -B "$dir" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_ARCHITECTURES="$cpu" -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DBUILD_TESTING=ON
    cmake --build "$dir" --parallel --target test_compute_host test_compute_scenarios \
        test_compute_capacity test_air_loader test_adapter_host test_air_parallel
    ctest --test-dir "$dir" --output-on-failure --no-tests=error -R '^native_'
done

tmp=$(mktemp -d "$build/.universal.XXXXXX")
cleanup() {
    rm -f "$tmp/$compute" "$tmp/$adapter" "$tmp/$snapshot" \
        "$tmp/test-arm64" "$tmp/test-x86_64"
    rmdir "$tmp"
}
trap cleanup EXIT

for name in "$compute" "$adapter" "$snapshot"; do
    /usr/bin/lipo -create "$build/arm64/macos/$name" "$build/x86_64/macos/$name" -output "$tmp/$name"
    /usr/bin/lipo "$tmp/$name" -verify_arch arm64 x86_64
    if [[ $name == "$snapshot" ]]; then continue; fi
    /usr/bin/codesign --force --sign - --timestamp=none "$tmp/$name"
    /usr/bin/codesign --verify --strict --all-architectures "$tmp/$name"
    expected=_hpa_get_api
    if [[ $name == "$adapter" ]]; then expected=_hpa_get_air_adapter; fi
    for cpu in arm64 x86_64; do
        exports=$(/usr/bin/nm -arch "$cpu" -gUj "$tmp/$name")
        if [[ $exports != "$expected" ]]; then
            echo "Unexpected $cpu exports in $name" >&2
            exit 1
        fi
    done
done

# Each architecture must run against the same relocated pair. The linked
# host resolves the adapter beside itself and takes no command-line paths.
for cpu in arm64 x86_64; do
    dir="$build/$cpu/macos"
    "$dir/test_compute_host" "$tmp/$compute"
    "$dir/test_adapter_host" "$tmp/$adapter"
    cp "$dir/test_air_parallel" "$tmp/test-$cpu"
    "$tmp/test-$cpu"
done
for name in "$compute" "$adapter" "$snapshot"; do
    mv -f "$tmp/$name" "$build/$name"
    echo "Verified local component: $build/$name"
done
