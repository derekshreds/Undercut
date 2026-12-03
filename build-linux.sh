#!/usr/bin/env bash
# Undercut - Linux release tarballs for x64 and arm64.
#
#   ./build-linux.sh [x64|arm64|all] [--skip-tests]          default: all
#
# On macOS (or with UNDERCUT_LINUX_IN_DOCKER=1) each architecture builds in a Debian 13 container, so Docker
# Desktop must be running. On Apple silicon the x64 container runs under emulation and takes longer.
# Docker Desktop's default 4 GB of memory limits the build to two parallel jobs; give it 8 GB or more in
# Settings > Resources for a faster build, or set UNDERCUT_JOBS.
# On a Debian or Ubuntu host it builds the host's own architecture directly, after you install the packages
# listed in Docs/Building.md.
#
# Output: out/release/<version>/Undercut-<version>-Linux-<arch>.tar.gz and SHA256SUMS-Linux.txt

set -euo pipefail
cd "$(dirname "$0")"
ROOT="$(pwd)"

ARCHES="all"
RUN_TESTS=1
while [[ $# -gt 0 ]]; do
    case "$1" in
        x64|arm64|all) ARCHES="$1" ;;
        --skip-tests) RUN_TESTS=0 ;;
        -h|--help) sed -n '2,13p' "$0"; exit 0 ;;
        *) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
    esac
    shift
done
[[ "$ARCHES" == all ]] && ARCHES="x64 arm64"

VERSION="$(sed -n 's/^project(Undercut VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "$VERSION" ]] || { echo "ERROR: could not read the version from CMakeLists.txt" >&2; exit 1; }
OUT="$ROOT/out/release/$VERSION"
mkdir -p "$OUT"

echo
echo "  ================================================"
echo "   Undercut $VERSION - Linux release ($ARCHES)"
echo "  ================================================"
echo

IN_DOCKER=0
[[ "$(uname -s)" != Linux || "${UNDERCUT_LINUX_IN_DOCKER:-}" == 1 ]] && IN_DOCKER=1

if [[ $IN_DOCKER == 1 ]]; then
    command -v docker >/dev/null 2>&1 || { echo "ERROR: install Docker Desktop to build Linux releases on this computer." >&2; exit 1; }
    docker info >/dev/null 2>&1 || { echo "ERROR: start Docker Desktop, then run this again." >&2; exit 1; }
    JUCE_MOUNT=()
    JUCE_PATH=""
    if [[ -f "$ROOT/build/deps/JUCE/CMakeLists.txt" ]]; then
        JUCE_MOUNT=(-v "$ROOT/build/deps/JUCE:/juce:ro")
        JUCE_PATH=/juce
    fi
    for arch in $ARCHES; do
        platform="linux/$([[ $arch == arm64 ]] && echo arm64 || echo amd64)"
        image="undercut-linux-builder:$arch"
        echo "[linux/$arch] Preparing the Debian 13 build image ($platform)..."
        docker build -q --platform "$platform" -t "$image" -f "$ROOT/Scripts/release/linux-builder.Dockerfile" "$ROOT/Scripts/release" >/dev/null
        # The build directory lives in a named volume, so later runs rebuild incrementally.
        docker run --rm --platform "$platform" \
            -v "$ROOT:/src:ro" -v "undercut-linux-build-$arch:/build" -v "$OUT:/out" \
            ${UNDERCUT_JOBS:+-e UNDERCUT_JOBS="$UNDERCUT_JOBS"} \
            ${JUCE_MOUNT[@]+"${JUCE_MOUNT[@]}"} "$image" \
            bash /src/Scripts/release/linux-build.sh /src /build /out "$arch" "$VERSION" "$RUN_TESTS" "$JUCE_PATH"
    done
else
    host="$(uname -m | sed 's/x86_64/x64/; s/aarch64/arm64/')"
    for arch in $ARCHES; do
        if [[ "$arch" != "$host" ]]; then
            echo "Skipping $arch: this $host host builds only $host natively (set UNDERCUT_LINUX_IN_DOCKER=1 to use Docker)."
            continue
        fi
        bash "$ROOT/Scripts/release/linux-build.sh" "$ROOT" "$ROOT/build/release-linux-$arch" "$OUT" "$arch" "$VERSION" "$RUN_TESTS" "$ROOT/build/deps/JUCE"
    done
fi

checksum() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
(cd "$OUT" && checksum Undercut-"$VERSION"-Linux-*.tar.gz > SHA256SUMS-Linux.txt)
echo
echo "Done: $OUT"
