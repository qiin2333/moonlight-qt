#!/bin/bash
set -euo pipefail

# Stage the strict r8 macOS C ABI from the same release as the Windows and
# Android runtimes instead of compiling it in the client CI. Mirrors
# stage-easytier.ps1: download the pinned runtime ZIP unless an archive is
# supplied, verify its digest, then install and sign it into the app bundle.
case "${1:?Specify arm64 or x86_64}" in
    arm64)
        sha256='02c89ec686d2c99b8e288595f4fb5cd92e5edc61214536da6a770d9f74f3585e'
        ;;
    x86_64)
        sha256='6675c14b45eb9ced8cd131b9ce12397e54dec17150d0405417454ab0d6ab0634'
        ;;
    *) echo "Unsupported macOS architecture: $1" >&2; exit 1 ;;
esac
arch=$1
bundle=${2:?Specify the app bundle}
archive=${3:-}

fail()
{
    echo "$1" >&2
    exit 1
}

work=$(mktemp -d "${TMPDIR:-/tmp}/moonlight-easytier-XXXXXXXX")
trap 'rm -rf "$work"' EXIT
if [ -z "$archive" ]; then
    archive="$work/strict-easytier-macos-$arch.zip"
    curl --fail --silent --show-error --location --retry 3 --output "$archive" \
        "https://github.com/AlkaidLab/EasyTier/releases/download/easytier-strict-v1-r8/strict-easytier-macos-$arch.zip"
fi
if [[ $(shasum -a 256 "$archive" | cut -d' ' -f1) != "$sha256" ]]; then
    fail "EasyTier archive SHA-256 mismatch"
fi
runtime="$work/runtime"
unzip -q "$archive" -d "$runtime"
for expected in libeasytier_ffi.dylib EasyTier-LICENSE.txt GPL-3.0.txt; do
    if [ ! -f "$runtime/$expected" ]; then
        fail "EasyTier archive is missing $expected"
    fi
done

source_dylib="$runtime/libeasytier_ffi.dylib"
if [[ $(otool -D "$source_dylib" | tail -n +2 | tr -d '[:space:]') != '@rpath/libeasytier_ffi.dylib' ]]; then
    fail "Unexpected EasyTier install name"
fi
# The library must load on a Mac without the build machine's Homebrew installation.
if otool -L "$source_dylib" | tail -n +3 | grep -Evq '^[[:space:]]+(/usr/lib/|/System/Library/)'; then
    otool -L "$source_dylib" >&2
    fail "Unexpected EasyTier runtime dependency"
fi
lipo "$source_dylib" -verify_arch "$arch"

dest="$bundle/Contents/Frameworks/libeasytier_ffi.dylib"
mkdir -p "$bundle/Contents/Frameworks" "$bundle/Contents/Resources"
install -m 755 "$source_dylib" "$dest"
# package-macos-app.sh signs nested code again for the release identity. An
# ad-hoc signature here keeps a staged single-arch slice loadable on its own.
codesign --force --sign - "$dest"
install -m 644 "$runtime/EasyTier-LICENSE.txt" "$bundle/Contents/Resources/EasyTier-LICENSE.txt"
install -m 644 "$runtime/GPL-3.0.txt" "$bundle/Contents/Resources/EasyTier-GPL-3.0.txt"
