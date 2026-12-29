#!/usr/bin/env bash
set -euo pipefail

# SDL 3.4.18 skips EGL setup when a borrowed Wayland window switches from
# Vulkan to OpenGL. Drop this backport once the pinned release includes it.
# https://github.com/libsdl-org/SDL/commit/b3f8367134a7a51d79441680a4a6596f1ad42bb9
fix=b3f8367134a7a51d79441680a4a6596f1ad42bb9
if ! git cat-file -e "$fix^" 2>/dev/null; then
    # The standalone AppImage workflow checks out only the release commit.
    git fetch --no-tags --depth=2 origin "$fix"
fi
git show --format= "$fix" | git apply -
