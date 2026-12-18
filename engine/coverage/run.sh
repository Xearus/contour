#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build="${CONTOUR_COVERAGE_BUILD_DIR:-"$root/build/coverage-final-clean"}"
report="${CONTOUR_COVERAGE_REPORT_DIR:-"$build/report"}"
image="${CONTOUR_COVERAGE_IMAGE:-localhost/contour-slicer-dev:latest}"
jobs="${CONTOUR_COVERAGE_BUILD_JOBS:-2}"

case "$build" in
    "$root"/build/coverage-*)
        ;;
    *)
        echo "Coverage build must be under $root/build/coverage-*" >&2
        exit 2
        ;;
esac

case "$report" in
    "$build"|"$build"/*)
        ;;
    *)
        echo "Coverage report must be inside $build" >&2
        exit 2
        ;;
esac

if [[ "${CONTOUR_COVERAGE_FRESH:-0}" == 1 ]]; then
    rm -rf -- "$build"
fi
mkdir -p "$build"

if [[ ! -f "$build/CMakeCache.txt" ]]; then
    podman run --rm --network none \
        -v "$root:/src:ro" \
        -v "$build:/build" \
        "$image" \
        cmake -S /src/engine -B /build -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCONTOUR_BUILD_SLICER=ON \
            -DCONTOUR_ENABLE_COVERAGE=ON
fi

podman run --rm --network none \
    -v "$root:/src:ro" \
    -v "$build:/build" \
    "$image" \
    cmake --build /build --parallel "$jobs"

find "$build" -name '*.gcda' -delete

podman run --rm --network none \
    -v "$root:/src:ro" \
    -v "$build:/build" \
    "$image" \
    ctest --test-dir /build --output-on-failure --parallel 1

mkdir -p "$report"
podman run --rm --network none \
    -v "$root:/src:ro" \
    -v "$build:/build" \
    "$image" \
    python3 /src/engine/coverage/report.py \
    --root /src --build /build --output "/build${report#"$build"}"

echo "Coverage report: $report/summary.md"
