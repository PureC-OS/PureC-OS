#!/bin/sh
set -eu
root=$1
repo=$2
stage=$3
pkg=$4
key=$root/rootfs/etc/pkg/keys/purec.pub

rm -rf "$stage"
mkdir -p "$stage/etc/pkg/keys"
conf=$stage.conf
printf '[options]\nArchitecture = x86_64\n' > "$conf"
if ls "$repo"/*.sig >/dev/null 2>&1 && [ -f "$key" ]; then
	printf 'SigLevel = Required\n' >> "$conf"
	cp "$key" "$stage/etc/pkg/keys/purec.pub"
else
	printf 'SigLevel = Never\n' >> "$conf"
fi

base="base libc libpurecrypt init sh coreutils net-tools disk-utils accounts system pkg installer core-tests"
files=
for name in $base; do
	found=$(ls "$repo/$name"-[0-9]*.pkg.tar.gz 2>/dev/null | head -n 1)
	[ -n "$found" ] || { echo "stage: package $name not found in $repo" >&2; exit 1; }
	files="$files $found"
done
"$pkg" --root "$stage" --config "$conf" --noconfirm --nodeps -U $files
"$pkg" --root "$stage" --config "$conf" --noconfirm -D --asdeps init sh coreutils net-tools disk-utils accounts system pkg >/dev/null
rm -rf "$stage/etc" "$conf"
find "$stage" -type f | wc -l
