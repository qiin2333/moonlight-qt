#!/bin/sh

set -eu

SOURCE_DIR=${1:?usage: build-pyrowave-runtime.sh SOURCE_DIR PREFIX [BUILD_TESTS]}
PREFIX=${2:?usage: build-pyrowave-runtime.sh SOURCE_DIR PREFIX [BUILD_TESTS]}
BUILD_TESTS=${3:-OFF}
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BUILD_DIR=${PYROWAVE_BUILD_DIR:-"$PREFIX/.pyrowave-build"}
PYROWAVE_ARCH=${PYROWAVE_ARCH:-$(uname -m)}

CMAKE_PLATFORM_ARGS=
if [ "$(uname -s)" = "Darwin" ]; then
    # Keep the runtime compatible with the minimum macOS version advertised
    # by the application, even when building on a newer CI runner.
    MOONLIGHT_MACOS_MIN_VERSION=$(plutil -extract LSMinimumSystemVersion raw "$SCRIPT_DIR/../app/Info.plist")
    CMAKE_PLATFORM_ARGS="-DCMAKE_OSX_DEPLOYMENT_TARGET=$MOONLIGHT_MACOS_MIN_VERSION -DCMAKE_OSX_ARCHITECTURES=$PYROWAVE_ARCH"
    if [ "$PYROWAVE_ARCH" != "$(uname -m)" ]; then
        # PyroWave and Granite use the target processor to select SSE flags.
        CMAKE_PLATFORM_ARGS="$CMAKE_PLATFORM_ARGS -DCMAKE_SYSTEM_NAME=Darwin -DCMAKE_SYSTEM_PROCESSOR=$PYROWAVE_ARCH"
    fi
fi

if [ ! -f "$SOURCE_DIR/CMakeLists.txt" ]; then
    echo "PyroWave source tree is missing: $SOURCE_DIR" >&2
    exit 1
fi

# The pinned Granite revision uses clock_nanosleep on every non-Windows
# platform. Darwin has no clock_nanosleep or TIMER_ABSTIME, so apply the small
# source-level compatibility patch before configuring the dependency. The
# checkout is a disposable CI directory (or a caller-owned source tree), and
# the patch is kept in this repository so the build remains reproducible.
if [ "$(uname -s)" = "Darwin" ]; then
    PATCH="$SCRIPT_DIR/pyrowave-granite-darwin.patch"
    GRANITE_DIR="$SOURCE_DIR/third_party/Granite"
    if git -C "$GRANITE_DIR" apply --check -p3 "$PATCH" >/dev/null 2>&1; then
        git -C "$GRANITE_DIR" apply -p3 "$PATCH"
    fi
fi

cmake -S "$SOURCE_DIR" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DPYROWAVE_BUILD_SHARED=ON \
    -DPYROWAVE_BUILD_TESTS="$BUILD_TESTS" \
    -DPYROWAVE_INSTALL=ON \
    -DPYROWAVE_UTILS=OFF \
    $CMAKE_PLATFORM_ARGS
cmake --build "$BUILD_DIR" --target install --parallel

PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}" \
    pkg-config --modversion pyrowave-shared

