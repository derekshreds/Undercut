#!/usr/bin/env bash
# Undercut - every release package this Mac makes:
#   the signed, notarized macOS disk image and the Linux arm64 tarball.
# The Windows PC makes the rest with build-releases.bat.
#
# Before running: put your signing values in .env.mac.local (see Docs/Building.md) and start Docker Desktop.
# Output: out/release/<version>/

set -euo pipefail
cd "$(dirname "$0")"

if ! command -v docker >/dev/null 2>&1 || ! docker info >/dev/null 2>&1; then
    echo "ERROR: start Docker Desktop first. The Linux arm64 build runs in it." >&2
    exit 1
fi

./build-mac.sh
./build-linux.sh arm64

VERSION="$(sed -n 's/^project(Undercut VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)"
echo
echo "Release files in out/release/$VERSION:"
ls -1 "out/release/$VERSION"
