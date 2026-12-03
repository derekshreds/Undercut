#!/usr/bin/env bash
# Build, test and package Undercut on Linux. build-linux.sh runs this inside the Debian container, or
# directly on a Linux host.
#
#   linux-build.sh SOURCE BUILD_DIR OUT_DIR ARCH VERSION RUN_TESTS [JUCE_DIR]

set -euo pipefail
SRC="$1"; BUILD="$2"; OUT="$3"; ARCH="$4"; VERSION="$5"; RUN_TESTS="$6"; JUCE="${7:-}"

JUCE_ARG=()
[[ -n "$JUCE" && -f "$JUCE/CMakeLists.txt" ]] && JUCE_ARG=(-DJUCE_SOURCE_DIR="$JUCE")
GENERATOR=()
command -v ninja >/dev/null 2>&1 && GENERATOR=(-G Ninja)

echo "[linux/$ARCH] Configuring..."
cmake -S "$SRC" -B "$BUILD" ${GENERATOR[@]+"${GENERATOR[@]}"} -DCMAKE_BUILD_TYPE=Release ${JUCE_ARG[@]+"${JUCE_ARG[@]}"}
echo "[linux/$ARCH] Building..."
# Large translation units need about 1.6 GB each, so size the parallel jobs to the memory available.
mem_kb="$(awk '/MemTotal/ {print $2}' /proc/meminfo)"
jobs=$(( mem_kb / 1600000 ))
(( jobs < 1 )) && jobs=1
(( jobs > $(nproc) )) && jobs="$(nproc)"
JOBS="${UNDERCUT_JOBS:-$jobs}"
echo "[linux/$ARCH] Using $JOBS parallel jobs."
cmake --build "$BUILD" --parallel "$JOBS" --target Undercut StudioPluginSuite TideRender UndercutUnpack

if [[ "$RUN_TESTS" == 1 ]]; then
    echo "[linux/$ARCH] Running the test suites under a virtual display..."
    xvfb-run -a ctest --test-dir "$BUILD" --output-on-failure
fi

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
echo "[linux/$ARCH] Staging..."
cmake --install "$BUILD" --prefix "$STAGE/Undercut" >/dev/null
xvfb-run -a "$STAGE/Undercut/Undercut" --export-factory-presets "$STAGE/Undercut/Factory presets" >/dev/null

WANT="$([[ "$ARCH" == arm64 ]] && echo 'ARM aarch64' || echo 'x86-64')"
while IFS= read -r -d '' f; do
    if file -b "$f" | grep -q '^ELF'; then
        file -b "$f" | grep -q "$WANT" || { echo "ERROR: $f is not $WANT: $(file -b "$f")" >&2; exit 1; }
    fi
done < <(find "$STAGE/Undercut" -type f -print0)

mkdir -p "$OUT"
TARBALL="$OUT/Undercut-$VERSION-Linux-$ARCH.tar.gz"
tar -czf "$TARBALL" -C "$STAGE" Undercut
echo "[linux/$ARCH] Done: $TARBALL"
