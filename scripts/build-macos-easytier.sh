#!/bin/bash
set -euo pipefail

# Build the strict r5 C ABI from the same release as the Windows core.
revision=e8f603460d35a737ac4f031fa9dc7ed35d13c0a5
case "$1" in
    arm64) target=aarch64-apple-darwin ;;
    x86_64) target=x86_64-apple-darwin ;;
    *) echo "Unsupported macOS architecture: $1" >&2; exit 1 ;;
esac
work="$2"
bundle="$3"
mkdir -p "$work"
# 固定源码路径：cargo 对本地路径依赖按 mtime 记录指纹，路径或时间戳变化都会让
# target 缓存失效。CI 会把 source 与 target 一起缓存（见 build-macos.yml），
# 命中时跳过重新拉取，保持指纹稳定。
src="$work/source"
patch_file="$(dirname "$0")/easytier-macos-instance-state.patch"
stamp="$work/.source-stamp"
want="$revision $(shasum -a 256 "$patch_file" | awk '{print $1}')"
if [[ -d "$src/.git" && "$(cat "$stamp" 2>/dev/null)" == "$want" ]]; then
    echo "Reusing cached EasyTier source at $revision"
else
    rm -rf "$src" "$stamp"
    mkdir -p "$src"
    git -C "$src" init --quiet
    git -C "$src" fetch --quiet --no-tags --depth=1 https://github.com/AlkaidLab/EasyTier.git "$revision"
    git -C "$src" checkout --quiet --detach "$revision"
    patch -d "$src" -p1 < "$patch_file"
    echo "$want" > "$stamp"
fi

export CARGO_TARGET_DIR="$work/target"
export CARGO_NET_GIT_FETCH_WITH_CLI=true
# Keep host proc-macro dylibs loadable by dyld while building the target.
# The upstream release profile strips their symbol tables too.
export CARGO_PROFILE_RELEASE_STRIP=none
unset CFLAGS CXXFLAGS LDFLAGS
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
# The library must load on a Mac without the runner's Homebrew installation.
if otool -L "$dest" | tail -n +3 | grep -Ev '^[[:space:]]+(/usr/lib/|/System/Library/)'; then
    echo "Unexpected EasyTier runtime dependency" >&2
    exit 1
fi
codesign --force --sign - "$dest"
lipo "$dest" -verify_arch "$1"
install -m 644 "$src/LICENSE" "$bundle/Contents/Resources/EasyTier-LICENSE.txt"
install -m 644 "$src/strict-easytier/GPL-3.0.txt" "$bundle/Contents/Resources/EasyTier-GPL-3.0.txt"
