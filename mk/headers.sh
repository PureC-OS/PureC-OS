#!/bin/sh
# Копирует ABI ядра (include/uapi) в libc или проверяет, что копия не разъехалась.
# headers.sh install|check ОТКУДА КУДА
set -e
mode=$1
from=$2
to=$3
bad=0
for n in $(cd "$from" && find . -name '*.h'); do
	cmp -s "$from/$n" "$to/$n" && continue
	if [ "$mode" = install ]; then
		mkdir -p "$to/${n%/*}"
		cp "$from/$n" "$to/$n"
		echo "headers: ${n#./} -> $to"
	else
		echo "ABI mismatch: $to/$n differs from $from/$n" >&2
		bad=1
	fi
done
for n in $(cd "$to" && find . -name '*.h'); do
	[ -f "$from/$n" ] || { echo "ABI mismatch: $to/$n is not in $from" >&2; bad=1; }
done
[ "$bad" = 0 ] || exit 1
[ "$mode" = install ] || echo "ABI check OK"
