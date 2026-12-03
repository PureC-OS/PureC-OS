#!/usr/bin/env bash
set -euo pipefail

readonly VERSION="3.02"
readonly SHA256="87336eba53b4acfe917424ab5d500d2b0054d9f5148d35c2273ccf2cfb712f0d"
readonly URL="https://www.nasm.us/pub/nasm/releasebuilds/${VERSION}/nasm-${VERSION}.tar.xz"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly DEST="${NASM_SRC_DIR:-${ROOT}/nasm}"

if [[ -f "${DEST}/asm/nasm.c" ]]; then
    echo "nasm sources already present in ${DEST}"
    exit 0
fi

work_dir="$(mktemp -d)"
trap 'rm -rf "${work_dir}"' EXIT
archive="${work_dir}/nasm-${VERSION}.tar.xz"

curl --fail --location --retry 3 --output "${archive}" "${URL}"
printf '%s  %s\n' "${SHA256}" "${archive}" | sha256sum --check --status
tar -xJf "${archive}" -C "${work_dir}"

mkdir -p "${DEST}"
cp -a "${work_dir}/nasm-${VERSION}/." "${DEST}/"
test -f "${DEST}/asm/nasm.c"
echo "nasm ${VERSION} unpacked into ${DEST}"
