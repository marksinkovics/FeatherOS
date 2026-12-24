#!/usr/bin/env bash
# Rewrites tools/cmake/cmake.patch from the edits made in deps/cmake-src, and marks it applied.
set -euo pipefail
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
git -C "$ROOT/deps/cmake-src" add -A
git -C "$ROOT/deps/cmake-src" diff --cached HEAD >"$ROOT/tools/cmake/cmake.patch"
cp "$ROOT/tools/cmake/cmake.patch" "$ROOT/deps/cmake-src.patch.applied"
