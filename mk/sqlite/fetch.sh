#!/bin/sh
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DEST="${SQLITE_SRC_DIR:-$ROOT/sqlite}"
VER="${SQLITE_VER:-3550000}"
YEAR="${SQLITE_YEAR:-2026}"
SHA3="${SQLITE_SHA3_256:-d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214}"
if [ ! -f "$DEST/sqlite3.c" ]; then
  tmp="$(mktemp -d)"
  curl -fsSL -o "$tmp/sqlite.zip" "https://www.sqlite.org/$YEAR/sqlite-amalgamation-$VER.zip"
  got="$(python3 -c 'import hashlib,sys; print(hashlib.sha3_256(open(sys.argv[1],"rb").read()).hexdigest())' "$tmp/sqlite.zip")"
  [ "$got" = "$SHA3" ] || { echo "sqlite: SHA3-256 mismatch: $got" >&2; rm -rf "$tmp"; exit 1; }
  unzip -q "$tmp/sqlite.zip" -d "$tmp"
  mkdir -p "$DEST"
  cp "$tmp/sqlite-amalgamation-$VER/"* "$DEST/"
  rm -rf "$tmp"
fi
echo "sqlite $VER" > "$ROOT/mk/sqlite/versions.txt"
