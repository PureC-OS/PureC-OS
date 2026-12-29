#!/bin/sh
set -e
mode=$1
from=$2
to=$3
bad=0
for f in "$from"/*.h; do
	n=${f##*/}
	cmp -s "$f" "$to/$n" && continue
	if [ "$mode" = install ]; then
		cp "$f" "$to/$n"
		echo "headers: $n -> $to"
	else
		echo "ABI mismatch: $to/$n differs from $f" >&2
		bad=1
	fi
done
for f in "$to"/*.h; do
	n=${f##*/}
	[ -f "$from/$n" ] || { echo "ABI mismatch: $f is not in $from" >&2; bad=1; }
done
[ "$bad" = 0 ] || exit 1
[ "$mode" = install ] || echo "ABI check OK"
