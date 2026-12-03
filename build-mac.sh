#!/usr/bin/env bash
# Undercut - signed and notarized macOS release (a universal build for Apple silicon and Intel Macs).
#
#   ./build-mac.sh [--arch universal|arm64|x86_64] [--skip-tests]
#
# Signing and notarization read the same variables as Snacks, from the gitignored .env.mac.local in the
# repository root (or the file named by UNDERCUT_SIGNING_ENV):
#
#   CSC_NAME                      Developer ID identity, "Your Name (TEAMID)". The "Developer ID Application:"
#                                 prefix is optional. List identities with: security find-identity -v -p codesigning
#   APPLE_ID                      Apple ID email of the Developer Program account
#   APPLE_TEAM_ID                 Ten-character Team ID
#   APPLE_APP_SPECIFIC_PASSWORD   App-specific password for notarytool (appleid.apple.com)
#
# NOTARY_KEYCHAIN_PROFILE can replace the three APPLE_* values with a notarytool keychain profile
# (xcrun notarytool store-credentials). Without CSC_NAME the build is ad hoc signed for local testing,
# and without notary credentials notarization is skipped.
#
# Output, in out/release/<version>/:
#   Undercut-<version>-macOS.dmg          the app, to drag into Applications (examples and licenses inside)
#   Undercut-<version>-macOS-extras.zip   the VST3 plug-ins for other hosts, factory presets and command-line tools
#   SHA256SUMS-macOS.txt
# UNDERCUT_MACOS_MIN sets the oldest supported macOS (default 12.0).

set -euo pipefail
cd "$(dirname "$0")"
ROOT="$(pwd)"

ARCH=universal
RUN_TESTS=1
while [[ $# -gt 0 ]]; do
    case "$1" in
        --arch) ARCH="${2:-}"; shift ;;
        --skip-tests) RUN_TESTS=0 ;;
        -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
        *) echo "Unknown option: $1 (see --help)" >&2; exit 2 ;;
    esac
    shift
done
case "$ARCH" in
    universal) OSX_ARCHS="arm64;x86_64"; EXPECTED_ARCHS="x86_64 arm64"; SUFFIX="" ;;
    arm64|x86_64) OSX_ARCHS="$ARCH"; EXPECTED_ARCHS="$ARCH"; SUFFIX="-$ARCH" ;;
    *) echo "Unknown architecture '$ARCH' (universal, arm64 or x86_64)" >&2; exit 2 ;;
esac
MACOS_MIN="${UNDERCUT_MACOS_MIN:-12.0}"

VERSION="$(sed -n 's/^project(Undercut VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "$VERSION" ]] || { echo "ERROR: could not read the version from CMakeLists.txt" >&2; exit 1; }

echo
echo "  ============================================"
echo "   Undercut $VERSION - macOS release ($ARCH)"
echo "  ============================================"
echo

# ---------------------------------------------------------------------------
# Tools: Xcode command-line tools, CMake, and Ninja when available
# ---------------------------------------------------------------------------
xcrun --find clang >/dev/null 2>&1 || { echo "ERROR: install the Xcode command-line tools: xcode-select --install" >&2; exit 1; }
CMAKE="$(command -v cmake || true)"
if [[ -z "$CMAKE" && -x "$ROOT/build/rebuild-tools/cmake/data/bin/cmake" ]]; then
    CMAKE="$ROOT/build/rebuild-tools/cmake/data/bin/cmake"
fi
if [[ -z "$CMAKE" || -z "$(command -v ninja || true)" ]] && command -v brew >/dev/null 2>&1; then
    echo "[tools] Installing CMake and Ninja with Homebrew..."
    brew install cmake ninja
    CMAKE="$(command -v cmake)"
fi
[[ -n "$CMAKE" ]] || { echo "ERROR: CMake 3.22 or newer is required (brew install cmake)" >&2; exit 1; }
CTEST="$(dirname "$CMAKE")/ctest"
GENERATOR=()
command -v ninja >/dev/null 2>&1 && GENERATOR=(-G Ninja)
JOBS="$(sysctl -n hw.ncpu)"
JUCE_ARG=()
[[ -f "$ROOT/build/deps/JUCE/CMakeLists.txt" ]] && JUCE_ARG=(-DJUCE_SOURCE_DIR="$ROOT/build/deps/JUCE")

# ---------------------------------------------------------------------------
# Signing and notarization settings
# ---------------------------------------------------------------------------
ENV_FILE="${UNDERCUT_SIGNING_ENV:-$ROOT/.env.mac.local}"
if [[ -f "$ENV_FILE" ]]; then
    echo "[env] Reading $ENV_FILE"
    # shellcheck disable=SC1090
    source "$ENV_FILE"
fi
IDENTITY="-"
if [[ -n "${CSC_NAME:-}" ]]; then
    IDENTITY="$CSC_NAME"
    [[ "$IDENTITY" == "Developer ID Application:"* ]] || IDENTITY="Developer ID Application: $IDENTITY"
    if ! security find-identity -v -p codesigning | grep -F "\"$IDENTITY\"" >/dev/null; then
        echo "ERROR: the signing identity is not in your keychain: $IDENTITY" >&2
        exit 1
    fi
    echo "[sign] Developer ID: $IDENTITY"
else
    echo "[sign] No CSC_NAME: ad hoc signature (runs on this Mac only)."
fi
NOTARY=()
if [[ -n "${NOTARY_KEYCHAIN_PROFILE:-}" ]]; then
    NOTARY=(--keychain-profile "$NOTARY_KEYCHAIN_PROFILE")
elif [[ -n "${APPLE_ID:-}" && -n "${APPLE_TEAM_ID:-}" && -n "${APPLE_APP_SPECIFIC_PASSWORD:-}" ]]; then
    NOTARY=(--apple-id "$APPLE_ID" --team-id "$APPLE_TEAM_ID" --password "$APPLE_APP_SPECIFIC_PASSWORD")
fi
if [[ ${#NOTARY[@]} -gt 0 && "$IDENTITY" != "-" ]]; then
    echo "[notarize] Will notarize with Apple and staple the tickets."
else
    NOTARY=()
    echo "[notarize] Skipped (needs CSC_NAME plus APPLE_ID, APPLE_TEAM_ID and APPLE_APP_SPECIFIC_PASSWORD)."
fi
echo

BUILD="$ROOT/build/release-macos-$ARCH"
OUT="$ROOT/out/release/$VERSION"
WORK="$OUT/work-macos"
APP="$WORK/Undercut.app"
EXTRAS="$WORK/Undercut extras"
DMG="$OUT/Undercut-$VERSION-macOS$SUFFIX.dmg"
EXTRAS_ZIP="$OUT/Undercut-$VERSION-macOS$SUFFIX-extras.zip"
rm -rf "$WORK" "$DMG" "$EXTRAS_ZIP" "$OUT/notarize-macos.zip"
mkdir -p "$WORK"

# ---------------------------------------------------------------------------
# 1. Build
# ---------------------------------------------------------------------------
echo "[1/6] Building ($OSX_ARCHS, macOS $MACOS_MIN or newer)..."
"$CMAKE" -S "$ROOT" -B "$BUILD" ${GENERATOR[@]+"${GENERATOR[@]}"} -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="$OSX_ARCHS" -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOS_MIN" ${JUCE_ARG[@]+"${JUCE_ARG[@]}"}
"$CMAKE" --build "$BUILD" --config Release --parallel "$JOBS" --target Undercut StudioPluginSuite TideRender UndercutUnpack
echo

# ---------------------------------------------------------------------------
# 2. Test
# ---------------------------------------------------------------------------
if [[ $RUN_TESTS == 1 ]]; then
    echo "[2/6] Running the test suites..."
    "$CTEST" --test-dir "$BUILD" -C Release --output-on-failure
else
    echo "[2/6] Tests skipped (--skip-tests)."
fi
echo

# ---------------------------------------------------------------------------
# 3. Stage: the app carries its examples and licenses; the extras hold everything else
# ---------------------------------------------------------------------------
echo "[3/6] Staging the app and extras..."
INSTALL="$WORK/install"
"$CMAKE" --install "$BUILD" --config Release --prefix "$INSTALL" >/dev/null
mv "$INSTALL/Undercut.app" "$APP"
mv "$INSTALL/Example Projects" "$APP/Contents/Resources/Example Projects"
cp -R "$INSTALL/Licenses" "$APP/Contents/Resources/Licenses"
mkdir -p "$EXTRAS"
mv "$INSTALL/VST3" "$INSTALL/Tools" "$INSTALL/Licenses" "$EXTRAS/"
rmdir "$INSTALL"
"$APP/Contents/MacOS/Undercut" --export-factory-presets "$EXTRAS/Factory presets" >/dev/null
MACHO=()
while IFS= read -r -d '' f; do
    file -b "$f" | grep -q 'Mach-O' && MACHO+=("$f")
done < <(find "$WORK" -type f -print0)
for f in "${MACHO[@]}"; do
    archs="$(lipo -archs "$f")"
    for want in $EXPECTED_ARCHS; do
        [[ " $archs " == *" $want "* ]] || { echo "ERROR: $f lacks $want (has: $archs)" >&2; exit 1; }
    done
done
echo "${#MACHO[@]} executables contain: $EXPECTED_ARCHS"
echo

# ---------------------------------------------------------------------------
# 4. Sign, inside out: tools, plug-ins, code inside the app, then the app
# ---------------------------------------------------------------------------
echo "[4/6] Signing..."
SIGN=(codesign --force --options runtime --sign "$IDENTITY")
if [[ "$IDENTITY" == "-" ]]; then SIGN+=(--timestamp=none); else SIGN+=(--timestamp); fi
for tool in "$EXTRAS/Tools/"*; do "${SIGN[@]}" "$tool"; done
for plugin in "$EXTRAS/VST3/"*.vst3; do "${SIGN[@]}" "$plugin"; done
for f in "${MACHO[@]}"; do
    if [[ "$f" == "$APP/Contents/"* && "$f" != "$APP/Contents/MacOS/Undercut" ]]; then "${SIGN[@]}" "$f"; fi
done
"${SIGN[@]}" --entitlements "$ROOT/Scripts/release/Undercut.entitlements" "$APP"
codesign --verify --deep --strict "$APP"
for plugin in "$EXTRAS/VST3/"*.vst3; do codesign --verify --deep --strict "$plugin"; done
for tool in "$EXTRAS/Tools/"*; do codesign --verify --strict "$tool"; done
echo "Signed the app, $(ls -d "$EXTRAS/VST3/"*.vst3 | wc -l | tr -d ' ') plug-ins and $(ls "$EXTRAS/Tools" | wc -l | tr -d ' ') tools."
echo

notarize() {
    local target="$1" result id status
    result="$(mktemp)"
    xcrun notarytool submit "$target" "${NOTARY[@]}" --wait --output-format json > "$result" || true
    id="$(plutil -extract id raw -o - "$result" 2>/dev/null || true)"
    status="$(plutil -extract status raw -o - "$result" 2>/dev/null || true)"
    rm -f "$result"
    echo "  $(basename "$target"): ${status:-no response} ${id:+(submission $id)}"
    if [[ "$status" != "Accepted" ]]; then
        [[ -n "$id" ]] && xcrun notarytool log "$id" "${NOTARY[@]}" || true
        echo "ERROR: notarization failed for $target" >&2
        exit 1
    fi
}

# ---------------------------------------------------------------------------
# 5. Notarize the app and extras together, then staple the app and plug-ins
# ---------------------------------------------------------------------------
if [[ ${#NOTARY[@]} -gt 0 ]]; then
    echo "[5/6] Notarizing the app, plug-ins and tools (this can take several minutes)..."
    ditto -c -k --keepParent "$WORK" "$OUT/notarize-macos.zip"
    notarize "$OUT/notarize-macos.zip"
    rm -f "$OUT/notarize-macos.zip"
    xcrun stapler staple -q "$APP"
    for plugin in "$EXTRAS/VST3/"*.vst3; do xcrun stapler staple -q "$plugin"; done
    echo "Stapled the app and plug-ins."
else
    echo "[5/6] Notarization skipped."
fi
echo

# ---------------------------------------------------------------------------
# 6. Disk image (app on the left, Applications on the right) and the extras zip
# ---------------------------------------------------------------------------
echo "[6/6] Creating the disk image and extras..."
DMGBUILD="$ROOT/build/dmgbuild-venv/bin/dmgbuild"
if [[ ! -x "$DMGBUILD" ]]; then
    echo "[tools] Installing dmgbuild, which lays out the disk image window..."
    python3 -m venv "$ROOT/build/dmgbuild-venv"
    "$ROOT/build/dmgbuild-venv/bin/pip" install -q "dmgbuild>=1.6,<2"
fi
"$DMGBUILD" -s "$ROOT/Scripts/release/dmg-settings.py" -D app="$APP" "Undercut" "$DMG" >/dev/null
ditto -c -k --keepParent "$EXTRAS" "$EXTRAS_ZIP"
if [[ "$IDENTITY" != "-" ]]; then
    codesign --force --timestamp --sign "$IDENTITY" "$DMG"
fi
if [[ ${#NOTARY[@]} -gt 0 ]]; then
    notarize "$DMG"
    xcrun stapler staple -q "$DMG"
    spctl --assess --type execute "$APP" && echo "Gatekeeper accepts the app."
fi
rm -rf "$WORK"
(cd "$OUT" && shasum -a 256 "$(basename "$DMG")" "$(basename "$EXTRAS_ZIP")" > "SHA256SUMS-macOS$SUFFIX.txt")
echo
echo "Done:"
echo "  $DMG"
echo "  $EXTRAS_ZIP"
