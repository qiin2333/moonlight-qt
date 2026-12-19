#!/bin/bash
# Called by generate-dmg.sh after deployment. The universal app has already been merged.
set -e

APP_BUNDLE=$1
INSTALLER_FOLDER=$2
VERSION=$3
PACKAGE_ARCH=$4
SOURCE_ROOT=$(cd "$(dirname "$0")/.." && pwd)

fail()
{
  echo "$1" >&2
  exit 1
}

mkdir -p "$INSTALLER_FOLDER"
DMG_STAGE=$(mktemp -d "$INSTALLER_FOLDER/.dmg-XXXXXXXX")
trap 'rm -rf "$DMG_STAGE"' EXIT

MAIN_BINARY=$APP_BUNDLE/Contents/MacOS/Moonlight
APPEX=$APP_BUNDLE/Contents/PlugIns/MoonlightFileProviderExtension.appex
APPEX_INFO=$APPEX/Contents/Info.plist
BUNDLE_ID=$(plutil -extract CFBundleIdentifier raw "$APP_BUNDLE/Contents/Info.plist")
APPEX_ID=$(plutil -extract CFBundleIdentifier raw "$APPEX_INFO")
APPEX_BINARY=$APPEX/Contents/MacOS/$(plutil -extract CFBundleExecutable raw "$APPEX_INFO")

if [ "$PACKAGE_ARCH" = universal ]; then
  for arch in arm64 x86_64; do
    for binary in "$APP_BUNDLE/Contents/Frameworks/libeasytier_ffi.dylib" "$MAIN_BINARY" "$APPEX_BINARY" "$APP_BUNDLE/Contents/Helpers/moonlight-clipboard-helper.app/Contents/MacOS/moonlight-clipboard-helper" "$APP_BUNDLE/Contents/MacOS/moonlight-usbd"; do
      lipo "$binary" -verify_arch "$arch"
    done
    nm -arch "$arch" -gU "$MAIN_BINARY" | grep -q PyrowaveVideoDecoder || fail "Missing $arch PyroWave decoder"
    otool -arch "$arch" -L "$MAIN_BINARY" | grep -q libpyrowave-shared || fail "Missing $arch PyroWave linkage"
  done
fi

SIGN_ARGS=(--force --sign "${SIGNING_IDENTITY:--}")
if [ -n "$SIGNING_IDENTITY" ]; then
  SIGN_ARGS+=(--timestamp)
fi
APP_SIGN_ARGS=("${SIGN_ARGS[@]}")
if [ -n "$SIGNING_IDENTITY" ]; then
  APP_SIGN_ARGS+=(--options runtime)
fi

sign_nested()
{
  if [ "$PACKAGE_ARCH" != universal ] && [ -z "$SIGNING_IDENTITY" ] && codesign --verify "$1" 2>/dev/null; then
    return 0
  fi
  codesign "${APP_SIGN_ARGS[@]}" "$1" || fail "Failed to sign $1"
}

# Qt also deploys native plug-ins below Resources/qml. Visit nested frameworks
# and their libraries inside out before sealing the surrounding app.
while IFS= read -r -d '' item; do
  sign_nested "$item"
done < <(find "$APP_BUNDLE/Contents" -depth \
  \( -type f \( -name '*.dylib' -o -name '*.so' \) -o -type d \( -name '*.framework' -o -name '*.xpc' -o -name '*.app' \) \) -print0)
# The clipboard helper is signed by the nested-bundle loop above (it lives in
# Contents/Helpers/moonlight-clipboard-helper.app); only the bare USB
# helper still sits directly in Contents/MacOS.
sign_nested "$APP_BUNDLE/Contents/MacOS/moonlight-usbd"

# Merging invalidates the extension signature. Recreate its distinct identifier,
# hardened runtime and configured entitlements before signing the containing app.
EXT_SIGN_ARGS=("${SIGN_ARGS[@]}" --options runtime --identifier "$APPEX_ID")
if [ -n "${MOONLIGHT_FILE_PROVIDER_APP_GROUP:-}" ]; then
  declared_group=$(plutil -extract NSExtension.NSExtensionFileProviderDocumentGroup raw "$APPEX_INFO")
  [ "$declared_group" = "$MOONLIGHT_FILE_PROVIDER_APP_GROUP" ] || fail "File Provider App Group differs from the prepared app"
  entitlements="$DMG_STAGE/FileProvider.entitlements"
  cp "$SOURCE_ROOT/file-mapping/mount/macos-fileprovider/MoonlightFileProviderExtension/MoonlightFileProviderExtension.entitlements" "$entitlements"
  /usr/libexec/PlistBuddy -c "Set :com.apple.security.application-groups:0 $declared_group" "$entitlements"
  # swiftc builds this extension as MH_DYLIB. Since macOS 15, codesign
  # otherwise drops library entitlements even when they are supplied explicitly.
  if [ "$(sw_vers -productVersion | cut -d. -f1)" -ge 15 ]; then
    EXT_SIGN_ARGS+=(--force-library-entitlements)
  fi
  EXT_SIGN_ARGS+=(--entitlements "$entitlements")
fi
codesign "${EXT_SIGN_ARGS[@]}" "$APPEX"
codesign "${APP_SIGN_ARGS[@]}" --identifier "$BUNDLE_ID" "$APP_BUNDLE"

echo Verifying app bundle signature
codesign --verify --deep --strict --all-architectures "$APP_BUNDLE"
for arch in $(lipo -archs "$MAIN_BINARY"); do
  for bundle in "$APP_BUNDLE" "$APPEX"; do
    expected=$(plutil -extract CFBundleIdentifier raw "$bundle/Contents/Info.plist")
    signed=$(codesign -d --arch "$arch" -v "$bundle" 2>&1 | sed -n 's/^Identifier=//p')
    [ "$signed" = "$expected" ] || fail "Unexpected $arch signing identifier for $bundle: $signed"
  done
  if [ -n "${MOONLIGHT_FILE_PROVIDER_APP_GROUP:-}" ]; then
    codesign -d --arch "$arch" --entitlements - --xml "$APPEX" > "$DMG_STAGE/signed.entitlements" 2>/dev/null
    signed_group=$(/usr/libexec/PlistBuddy -c 'Print :com.apple.security.application-groups:0' "$DMG_STAGE/signed.entitlements")
    [ "$signed_group" = "$MOONLIGHT_FILE_PROVIDER_APP_GROUP" ] || fail "Unexpected $arch signed File Provider App Group"
  fi
done

echo Verifying bundled PyroWave minimum macOS version
python3 - "$APP_BUNDLE" <<'PY' || fail "PyroWave runtime compatibility check failed!"
import pathlib
import plistlib
import re
import subprocess
import sys


def version(value):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", value):
        raise SystemExit(f"Invalid minimum macOS version: {value!r}")
    parts = [int(part) for part in value.split(".")]
    return tuple(parts + [0] * (3 - len(parts)))


bundle = pathlib.Path(sys.argv[1])
with (bundle / "Contents/Info.plist").open("rb") as info:
    declared = plistlib.load(info).get("LSMinimumSystemVersion")
app_version = version(declared)
libraries = sorted((bundle / "Contents/Frameworks").glob("libpyrowave*.dylib"))
if not libraries:
    raise SystemExit("App bundle is missing the PyroWave runtime")
for library in libraries:
    if not library.is_file():
        raise SystemExit(f"Missing PyroWave runtime file: {library}")
    commands = subprocess.check_output(["otool", "-arch", "all", "-l", str(library)], text=True)
    # otool prints one unindented file header for each architecture slice.
    slices = re.split(r"(?m)^\S.*:\s*$", commands)[1:]
    if not slices:
        raise SystemExit(f"Unable to parse otool output for {library.name}")
    for index, image in enumerate(slices):
        versions = []
        for command in re.split(r"(?m)^Load command [0-9]+\s*$", image)[1:]:
            kind = re.search(r"(?m)^\s*cmd (LC_BUILD_VERSION|LC_VERSION_MIN_MACOSX)\s*$", command)
            if not kind:
                continue
            field = "minos" if kind[1] == "LC_BUILD_VERSION" else "version"
            minimum = re.search(rf"(?m)^\s*{field}\s+(\S+)\s*$", command)
            if not minimum:
                raise SystemExit(f"Missing {field} in {library.name} slice {index}")
            versions.append(minimum[1])
        if not versions:
            raise SystemExit(f"No minimum macOS version in {library.name} slice {index}")
        for minimum in versions:
            if version(minimum) > app_version:
                raise SystemExit(f"{library.name} requires macOS {minimum}; app declares {declared}")
        print(f"{library.name} slice {index}: minimum macOS {', '.join(versions)} <= {declared}")
PY

echo Creating DMG
IMAGE_DIR=$DMG_STAGE
if [ "$SIGNING_IDENTITY" != "" ]; then
  create-dmg "$APP_BUNDLE" "$DMG_STAGE" --identity="$SIGNING_IDENTITY" --no-version-in-filename || fail "create-dmg failed!"
else
  if ! create-dmg "$APP_BUNDLE" "$DMG_STAGE" --no-version-in-filename --no-code-sign; then
    echo "create-dmg failed; falling back to hdiutil"
    IMAGE_DIR=$DMG_STAGE/fallback
    mkdir -p "$IMAGE_DIR/source"
    ditto "$APP_BUNDLE" "$IMAGE_DIR/source/Moonlight.app"
    hdiutil create -volname "Moonlight V+" -srcfolder "$IMAGE_DIR/source" -ov -format UDZO "$IMAGE_DIR/Moonlight.dmg" || fail "fallback hdiutil DMG creation failed!"
  fi
fi

# create-dmg names the image after CFBundleDisplayName, while the hdiutil
# fallback uses Moonlight.dmg. The staging directory was empty before packaging, so
# require exactly one generated image and use its real path from here on.
DMG_CANDIDATES=("$IMAGE_DIR"/*.dmg)
if [ "${#DMG_CANDIDATES[@]}" -ne 1 ] || [ ! -f "${DMG_CANDIDATES[0]}" ]; then
  fail "Expected exactly one generated DMG in $IMAGE_DIR"
fi
GENERATED_DMG="${DMG_CANDIDATES[0]}"

if [ "$NOTARY_KEYCHAIN_PROFILE" != "" ]; then
  echo Uploading to App Notary service
  xcrun notarytool submit --keychain-profile "$NOTARY_KEYCHAIN_PROFILE" --wait "$GENERATED_DMG" || fail "Notary submission failed"

  echo Stapling notary ticket to DMG
  xcrun stapler staple -v "$GENERATED_DMG" || fail "Notary ticket stapling failed!"
fi

mv "$GENERATED_DMG" "$INSTALLER_FOLDER/Moonlight-VPlus-$VERSION-$PACKAGE_ARCH.dmg"
echo Build successful
