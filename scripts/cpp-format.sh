#!/usr/bin/env bash
# Use the same changed-line formatting gate locally and on CI.
set -euo pipefail

mode="${1:---check}"
case "$mode" in
  --check|--fix) ;;
  *) echo "Usage: bash scripts/cpp-format.sh [--check|--fix] [base-ref]" >&2; exit 2 ;;
esac

cd "$(git rev-parse --show-toplevel)"
if ! command -v clang-format >/dev/null || ! command -v git-clang-format >/dev/null; then
  echo "Install the pinned formatter: pipx install clang-format==21.1.8" >&2
  exit 2
fi
if ! clang-format --version | grep -Eq '(^|[[:space:]])21\.1\.8([[:space:]]|$)'; then
  echo "Expected clang-format 21.1.8; install with pipx install clang-format==21.1.8" >&2
  exit 2
fi
base="${2:-$(git merge-base origin/master HEAD)}"
args=(--binary "$(command -v clang-format)" --style file --extensions c,cpp,h,mm)
if [[ "$mode" == "--fix" ]]; then
  # Explicit repair operates on the working tree, including unstaged edits.
  git clang-format --force "${args[@]}" "$base"
elif output=$(git clang-format --diff "${args[@]}" "$base" 2>&1); then
  echo "C++ formatting passed."
else
  status=$?
  printf '%s\n' "$output"
  echo "Fix with: bash scripts/cpp-format.sh --fix $base" >&2
  exit "$status"
fi
