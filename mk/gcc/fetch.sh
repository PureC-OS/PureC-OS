#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly DEST="${GCC_SRC_DIR:-${ROOT}/gcc}"
readonly CACHE="${GCC_FETCH_CACHE:-}"

fetch() {
    local name=$1 version=$2 ext=$3 sha=$4 url=$5 into=$6
    local archive="${work_dir}/${name}-${version}.tar.${ext}"
    if [[ -n "${CACHE}" && -f "${CACHE}/${name}-${version}.tar.${ext}" ]]; then
        cp "${CACHE}/${name}-${version}.tar.${ext}" "${archive}"
    else
        curl --fail --location --retry 3 --output "${archive}" "${url}"
    fi
    printf '%s  %s\n' "${sha}" "${archive}" | sha256sum --check --status
    tar -xf "${archive}" -C "${work_dir}"
    mkdir -p "${into}"
    cp -a "${work_dir}/${name}-${version}/." "${into}/"
}

if [[ -f "${DEST}/gcc/gcc.cc" && -f "${DEST}/gmp/gmp-impl.h" && -f "${DEST}/mpfr/src/mpfr.h" && -f "${DEST}/mpc/src/mpc.h" ]]; then
    echo "gcc sources already present in ${DEST}"
    exit 0
fi

mkdir -p "${ROOT}/bin"
work_dir="$(mktemp -d -p "${ROOT}/bin")"
trap 'rm -rf "${work_dir}"' EXIT

fetch gcc 16.2.0 xz e6738e29597f733270731aa90600f37ffdc045079dfc27ec7e8192cc81085c3e \
    https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz "${DEST}"
fetch gmp 6.3.0 xz a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898 \
    https://ftp.gnu.org/gnu/gmp/gmp-6.3.0.tar.xz "${DEST}/gmp"
fetch mpfr 4.2.2 xz b67ba0383ef7e8a8563734e2e889ef5ec3c3b898a01d00fa0a6869ad81c6ce01 \
    https://ftp.gnu.org/gnu/mpfr/mpfr-4.2.2.tar.xz "${DEST}/mpfr"
fetch mpc 1.4.1 xz 91204cd32f164bd3b7c992d4a6a8ce6519511aadab30f78b6982d0bf8d73e931 \
    https://ftp.gnu.org/gnu/mpc/mpc-1.4.1.tar.xz "${DEST}/mpc"

echo "gcc 16.2.0 with gmp 6.3.0, mpfr 4.2.2 and mpc 1.4.1 unpacked into ${DEST}"
