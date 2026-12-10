#!/bin/bash
set -euo pipefail

# Build the strict r4 C ABI from the same release as the Windows core.
revision=8362b791785512b69553ebf9da48887ce770c1dd
case "$1" in
    arm64) target=aarch64-apple-darwin ;;
    x86_64) target=x86_64-apple-darwin ;;
    *) echo "Unsupported macOS architecture: $1" >&2; exit 1 ;;
esac
work="$2"
bundle="$3"
mkdir -p "$work"
src=$(mktemp -d "$work/source-XXXXXXXX")
trap 'rm -rf "$src"' EXIT
git -C "$src" init --quiet
git -C "$src" fetch --quiet --no-tags --depth=1 https://github.com/AlkaidLab/EasyTier.git "$revision"
git -C "$src" checkout --quiet --detach "$revision"

export CARGO_TARGET_DIR="$work/target"
export CARGO_NET_GIT_FETCH_WITH_CLI=true
export CARGO_PROFILE_RELEASE_LTO=thin
export CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
export MACOSX_DEPLOYMENT_TARGET
MACOSX_DEPLOYMENT_TARGET=$(plutil -extract LSMinimumSystemVersion raw "$bundle/Contents/Info.plist")
rustup target add --toolchain 1.95.0 "$target"
(cd "$src" && cargo +1.95.0 build --locked --release --target "$target" \
    -p easytier-ffi --no-default-features --features c-abi)
dest="$bundle/Contents/Frameworks/libeasytier_ffi.dylib"
mkdir -p "$bundle/Contents/Frameworks" "$bundle/Contents/Resources"
install -m 755 "$CARGO_TARGET_DIR/$target/release/libeasytier_ffi.dylib" "$dest"
install_name_tool -id @rpath/libeasytier_ffi.dylib "$dest"
codesign --force --sign - "$dest"
lipo "$dest" -verify_arch "$1"
install -m 644 "$src/strict-easytier/GPL-3.0.txt" "$bundle/Contents/Resources/EasyTier-LICENSE.txt"
