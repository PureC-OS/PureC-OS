#!/bin/sh
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DEST="${CPYTHON_SRC_DIR:-$ROOT/cpython}"
TAG="${CPYTHON_TAG:-v3.14.10}"
if [ ! -d "$DEST/.git" ]; then
  git clone --depth 1 --branch "$TAG" https://github.com/python/cpython.git "$DEST"
fi
echo "cpython $(git -C "$DEST" rev-parse HEAD) $(git -C "$DEST" describe --tags 2>/dev/null)" > "$ROOT/mk/cpython/versions.txt"
