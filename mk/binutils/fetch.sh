#!/usr/bin/env bash
set -euo pipefail

readonly VERSION="2.47"
readonly SHA256="154ab23b60070e8f27013c22977f1129425d67d1e8acd6e13010e617811e4cff"
readonly URL="https://ftp.gnu.org/gnu/binutils/binutils-${VERSION}.tar.xz"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly DEST="${BINUTILS_SRC_DIR:-${ROOT}/binutils}"

if [[ -f "${DEST}/bfd/bfd.c" ]]; then
    echo "binutils sources already present in ${DEST}"
    exit 0
fi

work_dir="$(mktemp -d)"
trap 'rm -rf "${work_dir}"' EXIT
archive="${work_dir}/binutils-${VERSION}.tar.xz"

curl --fail --location --retry 3 --output "${archive}" "${URL}"
printf '%s  %s\n' "${SHA256}" "${archive}" | sha256sum --check --status
tar -xJf "${archive}" -C "${work_dir}"

mkdir -p "${DEST}"
cp -a "${work_dir}/binutils-${VERSION}/." "${DEST}/"
test -f "${DEST}/bfd/bfd.c"
echo "binutils ${VERSION} unpacked into ${DEST}"
