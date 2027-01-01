#!/bin/bash

# This script requires create-dmg to be installed from https://github.com/sindresorhus/create-dmg
BUILD_CONFIG=$1
MODE=${2:-}

fail()
{
	echo "$1" 1>&2
	exit 1
}

if [ "$BUILD_CONFIG" != "Debug" ] && [ "$BUILD_CONFIG" != "Release" ]; then
  fail "Invalid build configuration - expected 'Debug' or 'Release'"
fi

case "$MODE" in
  ""|--prepare-app|--package-universal) ;;
  *) fail "Unknown packaging option: $MODE" ;;
esac
[ "$#" -le 2 ] || fail "Too many arguments"

BUILD_ROOT=${MOONLIGHT_BUILD_ROOT:-$PWD/build}
SOURCE_ROOT=$PWD
BUILD_FOLDER=$BUILD_ROOT/build-$BUILD_CONFIG
INSTALLER_FOLDER=$BUILD_ROOT/installer-$BUILD_CONFIG

VERSION=$(python3 "$SOURCE_ROOT/scripts/derive-version.py" --source-root "$SOURCE_ROOT" --field artifact) || fail "Cannot determine artifact version"

SIGNING_IDENTITY=${SIGNING_IDENTITY:-${SIGNING_PROVIDER_SHORTNAME:-}}

[ "$SIGNING_IDENTITY" == "" ] || git diff-index --quiet HEAD -- || fail "Signed release builds must not have unstaged changes!"

export SIGNING_IDENTITY
APP_BUNDLE=$BUILD_FOLDER/app/Moonlight.app

package_dmg()
{
  bash "$SOURCE_ROOT/scripts/package-macos-app.sh" "$APP_BUNDLE" "$INSTALLER_FOLDER" "$VERSION" "$1"
}

if [ "$MODE" = "--package-universal" ]; then
  package_dmg universal
  exit $?
fi

# Keep every bundled helper compatible with the minimum macOS version declared by the app.
MOONLIGHT_MACOS_MIN_VERSION=$(
  plutil -extract LSMinimumSystemVersion raw "$SOURCE_ROOT/app/Info.plist"
) || fail "Cannot read LSMinimumSystemVersion"

# Determine target architecture before preparing dependencies so the PyroWave
# runtime is built for the same slice as the application.
if [ -z "$MOONLIGHT_ARCH" ]; then
  MOONLIGHT_ARCH=$(uname -m)
  # Normalise: Apple Silicon reports arm64, Rosetta reports x86_64
  if [ "$MOONLIGHT_ARCH" = "arm64" ]; then
    MOONLIGHT_ARCH="arm64"
  else
    MOONLIGHT_ARCH="x86_64"
  fi
fi
export PYROWAVE_ARCH="$MOONLIGHT_ARCH"

echo Updating dependencies
if [ "${MOONLIGHT_SKIP_DEPS:-0}" = "1" ]; then
  echo "Using dependencies prepared by the caller"
else
  python3 "$SOURCE_ROOT/setup-deps.py" || fail "Dependency setup failed!"
fi
export PKG_CONFIG_PATH="$SOURCE_ROOT/libs/mac/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

echo Cleaning output directories
rm -rf "$BUILD_FOLDER"
mkdir -p "$BUILD_FOLDER" || fail "Cannot create build directory"
if [ "$MODE" != "--prepare-app" ]; then
  rm -rf "$INSTALLER_FOLDER"
fi

# Enable LTO for official builds
export CFLAGS=-flto=thin
export CXXFLAGS=-flto=thin
export LDFLAGS=-flto=thin
if [ -n "${MOONLIGHT_THINLTO_CACHE:-}" ]; then
  mkdir -p "$MOONLIGHT_THINLTO_CACHE" || fail "Cannot create ThinLTO cache"
  LDFLAGS+=" -Wl,-cache_path_lto,$MOONLIGHT_THINLTO_CACHE"
fi

QMAKE_OPTIONS=()
if [ "${MOONLIGHT_USE_CCACHE:-0}" = "1" ]; then
  command -v ccache >/dev/null || fail "MOONLIGHT_USE_CCACHE requires ccache"
  # Prefix the compilers chosen by qmake, preserving their SDK flags and the original linker.
  QMAKE_OPTIONS=(-after 'QMAKE_CC~=s/^/ccache /' 'QMAKE_CXX~=s/^/ccache /')
  export CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache
fi

echo "Configuring the project for architecture: $MOONLIGHT_ARCH"
pushd $BUILD_FOLDER
QMAKE_LOG=$BUILD_FOLDER/qmake.log
if ! qmake "$SOURCE_ROOT/moonlight-qt.pro" QMAKE_APPLE_DEVICE_ARCHS="$MOONLIGHT_ARCH" "${QMAKE_OPTIONS[@]}" >"$QMAKE_LOG" 2>&1; then
  cat "$QMAKE_LOG"
  fail "Qmake failed!"
fi
cat "$QMAKE_LOG"
grep -q "test pyrowave succeeded" "$BUILD_FOLDER/config.log" || fail "PyroWave compile/link probe did not succeed in the macOS build!"
popd

echo Compiling Moonlight in $BUILD_CONFIG configuration
pushd $BUILD_FOLDER
make -j$(sysctl -n hw.logicalcpu) $(echo "$BUILD_CONFIG" | tr '[:upper:]' '[:lower:]') || fail "Make failed!"
MAIN_BINARY=$BUILD_FOLDER/app/Moonlight.app/Contents/MacOS/Moonlight
nm -gU "$MAIN_BINARY" | grep -q "PyrowaveVideoDecoder" || fail "macOS binary does not contain PyrowaveVideoDecoder!"
otool -L "$MAIN_BINARY" | grep -q "libpyrowave-shared" || fail "macOS binary is not linked to libpyrowave-shared!"
popd

# USB 转发 helper（usbipdcpp + libusb 静态构建，见 usb-helper/README.md）。
# 独立 build 目录按架构隔离（本脚本可能对不同架构各跑一次，BUILD_ROOT 是共
# 享的），configure 前清掉防陈旧缓存；主工程的 LTO 环境变量不带给它。
echo Building USB forwarding helper
USB_HELPER_BUILD=$BUILD_ROOT/usb-helper-$MOONLIGHT_ARCH
rm -rf "$USB_HELPER_BUILD"
(
  unset CFLAGS CXXFLAGS LDFLAGS
  cmake -S "$SOURCE_ROOT/usb-helper" -B "$USB_HELPER_BUILD" \
    -DCMAKE_BUILD_TYPE=$BUILD_CONFIG \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MOONLIGHT_MACOS_MIN_VERSION" \
    -DCMAKE_OSX_ARCHITECTURES=$MOONLIGHT_ARCH || exit 1
  cmake --build "$USB_HELPER_BUILD" -j$(sysctl -n hw.logicalcpu) || exit 1
) || fail "USB helper build failed!"

if [ "$MODE" != "--prepare-app" ] || [ "${MOONLIGHT_BUILD_DSYM:-0}" = 1 ]; then
  echo Saving dSYM file
  DSYM_PATH=$INSTALLER_FOLDER/Moonlight-$VERSION.dsym
  mkdir -p "$INSTALLER_FOLDER" || fail "Cannot create installer directory"
  rm -rf "$DSYM_PATH"
  dsymutil "$APP_BUNDLE/Contents/MacOS/Moonlight" -o "$DSYM_PATH" || fail "dSYM creation failed!"
fi

echo Creating app bundle
EXTRA_ARGS=
if [ "$BUILD_CONFIG" == "Debug" ]; then EXTRA_ARGS="$EXTRA_ARGS -use-debug-libs"; fi
# The universal bundle is signed after lipo has selected both native slices.
if [ "$MODE" = "--prepare-app" ]; then EXTRA_ARGS="$EXTRA_ARGS -no-codesign"; fi
echo Extra deployment arguments: $EXTRA_ARGS

# Qt 6.10+ can ship the Mimer SQL driver with an absolute dependency on
# /usr/local/lib/libmimerapi.dylib, which is not present on GitHub's macOS
# runners. Moonlight doesn't use Qt SQL plugins, so remove the problematic
# plugin in CI before macdeployqt scans Qt's plugin tree.
if [ "$GITHUB_ACTIONS" == "true" ]; then
  QT_PLUGIN_DIR=`qmake -query QT_INSTALL_PLUGINS 2>/dev/null`
  if [ -n "$QT_PLUGIN_DIR" ]; then
    rm -f "$QT_PLUGIN_DIR/sqldrivers/libqsqlmimer.dylib"
  fi
fi

echo Copying clipboard helper bundle into app bundle
# The helper must stay inside its own LSUIElement .app bundle: a bare
# executable under Contents/MacOS is attributed to the main bundle by Launch
# Services and gets a second Dock icon during streaming. Nested helper code
# belongs under Contents/Helpers (TN2206): code under Contents/Resources is
# additionally sealed as a resource by the outer signature.
HELPER_BUNDLE=$BUILD_FOLDER/clipboard-helper/moonlight-clipboard-helper.app
if [ ! -d "$HELPER_BUNDLE" ]; then
  HELPER_BUNDLE=$BUILD_FOLDER/clipboard-helper/$BUILD_CONFIG/moonlight-clipboard-helper.app
fi
if [ ! -d "$HELPER_BUNDLE" ]; then
  HELPER_BUNDLE=$BUILD_FOLDER/clipboard-helper/$(echo "$BUILD_CONFIG" | tr '[:upper:]' '[:lower:]')/moonlight-clipboard-helper.app
fi
[ -d "$HELPER_BUNDLE" ] || fail "Clipboard helper bundle not found!"
mkdir -p $BUILD_FOLDER/app/Moonlight.app/Contents/Helpers
cp -R "$HELPER_BUNDLE" $BUILD_FOLDER/app/Moonlight.app/Contents/Helpers/ || fail "Clipboard helper copy failed!"

echo Copying USB forwarding helper into app bundle
cp "$USB_HELPER_BUILD/moonlight-usbd" $BUILD_FOLDER/app/Moonlight.app/Contents/MacOS/ || fail "USB helper copy failed!"

# macdeployqt only rewrites Qt references in the main executable and the
# plugins it deploys, so the clipboard helper has to be named explicitly with
# -executable. Otherwise it keeps the build machine's absolute Qt paths, which
# either don't exist on the user's machine or pull a second copy of Qt into the
# process alongside the bundled one. Either way the helper aborts at startup
# and clipboard sync silently disables itself.
macdeployqt $BUILD_FOLDER/app/Moonlight.app $EXTRA_ARGS -executable=$BUILD_FOLDER/app/Moonlight.app/Contents/Helpers/moonlight-clipboard-helper.app/Contents/MacOS/moonlight-clipboard-helper -executable=$BUILD_FOLDER/app/Moonlight.app/Contents/MacOS/moonlight-usbd -qmldir=$SOURCE_ROOT/app/gui -appstore-compliant || fail "macdeployqt failed!"

# macdeployqt rewrites the nested helper's direct Qt references relative to the
# outer bundle (@loader_path/../../../../Frameworks), but the helper keeps its
# build-time rpath (@executable_path/../Frameworks), which resolves to an empty
# directory inside the nested bundle. The deployed frameworks reference each
# other through @rpath (e.g. QtGui -> QtCore), so without the outer Frameworks
# directory on the helper's rpath, dyld cannot resolve them on a Mac without
# Qt.
HELPER_APP=$BUILD_FOLDER/app/Moonlight.app/Contents/Helpers/moonlight-clipboard-helper.app
HELPER_BIN=$HELPER_APP/Contents/MacOS/moonlight-clipboard-helper
if ! otool -l "$HELPER_BIN" | grep -q "@executable_path/../../../../Frameworks"; then
  install_name_tool -add_rpath @executable_path/../../../../Frameworks "$HELPER_BIN" || fail "Clipboard helper rpath fix failed!"
fi

# Qt 6.12 resolves the helper's plugin path relative to the deployed frameworks
# (outer Contents/PlugIns), but Qt 6.11 does not reach it from the nested
# bundle and aborts with "Could not find the Qt platform plugin cocoa". The
# helper's qt.conf pins Prefix to the outer Contents (three levels up from the
# helper bundle's own Contents directory) so both versions load the cocoa
# plugin from the outer PlugIns. It must be in place before the packaging step
# signs the bundle.
mkdir -p "$HELPER_APP/Contents/Resources"
cp "$SOURCE_ROOT/clipboard-helper/qt.conf" "$HELPER_APP/Contents/Resources/qt.conf" || fail "Clipboard helper qt.conf copy failed!"

echo Staging strict EasyTier library into app bundle
bash "$SOURCE_ROOT/scripts/stage-easytier-macos.sh" "$MOONLIGHT_ARCH" "$APP_BUNDLE" "${EASYTIER_MACOS_ARCHIVE:-}" || fail "EasyTier staging failed"

echo Building File Provider extension into app bundle
bash "$SOURCE_ROOT/scripts/build-macos-fileprovider-extension.sh" "$SOURCE_ROOT" "$BUILD_FOLDER" "$BUILD_FOLDER/app/Moonlight.app" "$MOONLIGHT_ARCH" || fail "File Provider extension build failed"

echo Removing dSYM files from app bundle
find "$APP_BUNDLE" -type d -name '*.dSYM' -prune -exec rm -rf {} + || fail "Failed to remove dSYMs from app bundle"

if [ "$MODE" = "--prepare-app" ]; then
  echo "Prepared $MOONLIGHT_ARCH app at $APP_BUNDLE"
  exit 0
fi

package_dmg "$MOONLIGHT_ARCH"
