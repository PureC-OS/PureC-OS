#!/bin/sh
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DEST="${OPENSSL_SRC_DIR:-$ROOT/openssl}"
TAG="${OPENSSL_TAG:-openssl-4.1.1}"
if [ ! -d "$DEST/.git" ]; then
  git clone --depth 1 --branch "$TAG" https://github.com/openssl/openssl.git "$DEST"
fi
echo "openssl $(git -C "$DEST" rev-parse HEAD) $(git -C "$DEST" describe --tags 2>/dev/null)" > "$ROOT/mk/openssl/versions.txt"
