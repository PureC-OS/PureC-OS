# Ported Software From PureC OS

This document enumerates the third-party software that has been ported to
PureC OS, the location of its sources in-tree, the upstream origin and version,
the scope of each port, and its integration status. It is intended to give
contributors a factual starting point without requiring reverse-engineering of
the build system.

## Overview

| Software | Upstream version | Upstream license | In-tree location | Kernel / Userspace | Ships in rootfs | Status |
|---|---|---|---|---|---|---|
| Lua | 5.4.8 | MIT | `programs/PureC-OS-Core-Programs/lua/` | Userspace | pkg `lua` (Trusted registry) | Working (REPL); `math` lib planned |
| Vim | 9.2 (patch 1252) | Vim license | `vim/` (external checkout), `mk/vim/` | Userspace | pkg `vim` (Trusted registry) | Working in VirtualBox and on real hardware (tiny features); input echo lags behind fast typing |
| MicroPython | ~1.30-preview | MIT | `programs/PureC-OS-Core-Programs/micropython/` | Userspace | pkg `micropython` (Trusted registry) | Working (REPL); no floats |
| TinyCC (PureC-TCC) | 0.9.28rc | LGPL-2.1 | `tcc/` | Userspace | pkg `tcc` (Trusted registry) | Working (compile & run); self-hosting: rebuilds itself inside the OS from sources fetched with curl |
| Git | 2.56.1 (`mk/git/versions.txt`, `v2.56.1-493-g9354c5f040`) | GPL-2.0 | `git/` (fetched checkout, see `mk/git/fetch.sh`), `mk/git/` | Userspace | pkg `git` (Trusted registry) | Builds; HTTPS clone reported working in the VM |
| Qt 6 (qtbase) | 6.12.0 (`mk/qt/versions.txt`) | LGPL-3.0 / commercial | `mk/qt/`, `programs/PureC-OS-QT-Terminal`, `programs/PureC-OS-QT-Login` | Userspace (static) | inside pkg `terminal` and `login` | Static build for the Terminal and Login packages; guest run not verified |
| SDL2 | 2.33.0 | zlib | `SDL/` | Userspace (lib) | Not shipped | Working; software rendering only |
| SDL2_mixer | n/a — in-house shim | n/a | `src/libsdl2_mixer/` | Userspace (lib) | via consumers | Working (channels + OPL hook) |
| Chocolate Doom | 3.1.1 | GPL-2.0 | `chocolate-doom/`, `src/chocolate/` | Userspace | pkg `doom` (Trusted registry) | Working in VirtualBox and on real hardware; Doom only, no netplay |
| GNU Make | 4.4.1 | GPL-3.0-or-later | `gnumake/`, `src/make/` | Userspace | pkg `make` (Trusted registry) | Working in VirtualBox: real Makefiles with `tcc`, rebuild by mtime; `-j1` only |
| NASM | 3.02 | BSD-2-Clause | `nasm/` (fetched tarball, see `mk/nasm/fetch.sh`), `mk/nasm/` | Userspace | pkg `nasm` (Trusted registry) | Working in VirtualBox: kernel `smp.asm` assembled in the OS is byte-identical to the host build; first step of the self-hosting toolchain |
| GNU binutils | 2.47 | GPL-3.0-or-later | `binutils/` (fetched tarball, see `mk/binutils/fetch.sh`), `mk/binutils/`, `mk/cross/x86_64-purec-gcc` | Userspace | pkg `binutils` | Working in VirtualBox: `as` + `ld` build and run programs, `ld` links C objects against `libpurec.a`, `objdump -d` works |
| GCC | 16.2.0 (with GMP 6.3.0, MPFR 4.2.2, MPC 1.4.1) | GPL-3.0-or-later (runtime exception for libgcc) | `gcc/` (fetched tarballs, see `mk/gcc/fetch.sh`), `mk/gcc/`, `mk/cross/x86_64-purec-g++` | Userspace | pkg `gcc` | Working in VirtualBox: `gcc hello.c -o hello && ./hello` compiles, links and runs inside the OS; C and C++ (`g++` on libc++); the kernel is built inside the OS with it |
| Freedoom | 0.13.0 | BSD-3-Clause (assets) | `freedoom/`, `assets/doom/` | Data only | inside pkg `doom` | Working (Phase 1) |
| doomgeneric | unspecified | GPL-2.0 | `src/doom/` (+ external clone) | Userspace | Not shipped | Fallback driver; build skipped without sources |
| OpenSSL | 4.1.1 | Apache-2.0 | `openssl/` (fetched, see `mk/openssl/fetch.sh`), `mk/openssl/` | Userspace (static libs + tool) | pkg `openssl` 4.1.1-1 (Trusted registry) | Working in VirtualBox: `openssl version`, `rand`, `dgst`, `speed`, TLS 1.3 `s_client` with certificate verification; x86_64 assembler enabled, AVX variants off |
| CPython | 3.14.10 (tag `v3.14.10`) | PSF-2.0 | `cpython/` (fetched, see `mk/cpython/fetch.sh`), `mk/cpython/` | Userspace | Not packaged yet (installed by hand into `/usr` for testing) | Working in VirtualBox: static `python3` with 83 built-in modules; runs the kernel build scripts `ksyms.py` and `build_db.py` inside the OS |
| SQLite | 3.55.0 (amalgamation) | Public domain | `sqlite/` (fetched, see `mk/sqlite/fetch.sh`), `mk/sqlite/` | Userspace (static lib + tool) | Not packaged yet | Working in VirtualBox: `sqlite3` shell and the Python `sqlite3` module |
| libc-dev (PureC libc headers and static libraries) | 2.1.0 | in-house | `programs/PureC-OS-Core-Programs/libc/` | Userspace (headers + static libs) | pkg `libc-dev` 2.1.0-1 (Trusted registry) | Working: hosted headers, `libpurec.a`, `libpurefs.a` and `crt0.o` that `gcc`/`g++` need inside the OS |
| wolfSSL | 5.9.4 | GPLv2/3 or commercial | `wolfssl/` | Userspace (lib) | via consumers | Userspace TLS in use by `httpsget`, curl, git, pkg and NetSurf (verified in the VM); the unused kernel module is no longer built by `make kernel` or shipped |
| curl | 8.24.0-DEV | curl (MIT-style) | `curl/`, `mk/curl/` | Userspace | `/usr/bin/curl` (base manifest) | Working: HTTP and HTTPS (wolfSSL), gzip; IPv4 only |
| NetSurf | submodule `netsurf/` (no release tag) | GPL-2.0 | `netsurf/`, `mk/netsurf/` | Userspace | Not shipped | Working: framebuffer frontend in a PureC window, HTTPS, images, Cyrillic; no JavaScript, no SVG |
| NetSurf libraries (libcss, libdom, libhubbub, libparserutils, libwapcaplet, libnsgif, libnsbmp, libnsutils, libnslog, libnsfb, libutf8proc) | pinned in `mk/netsurf/versions.txt` | MIT | `netsurf-libs/` (fetched, git-ignored) | Userspace (static libs) | Static libs for the NetSurf build; not shipped | Working (built by their own buildsystem into `bin/ns-stage`) |
| zlib | 1.3.1 | zlib | `netsurf-libs/zlib/` | Userspace (static lib) | linked into curl (and NetSurf when built) | Working |
| libpng | 1.6.47 | libpng | `netsurf-libs/libpng/` | Userspace (static lib) | linked into NetSurf | Working |
| libjpeg-turbo | 2.1.5.1 (no SIMD) | BSD / IJG / zlib | `netsurf-libs/libjpeg-turbo/`, `mk/netsurf/jpeg/` | Userspace (static lib) | linked into NetSurf | Working |
| expat | 2.6.4 | MIT | `netsurf-libs/libexpat/`, `mk/netsurf/expat/` | Userspace (static lib) | linked into NetSurf (libdom XML binding) | Working |
| GNU Unifont (glyph data only) | 16.0.01 | GPL-2.0+ with font exception / OFL-1.1 | `netsurf-libs/unifont.hex` | Data (compiled into NetSurf) | inside the `netsurf` binary (not shipped) | Cyrillic block U+0400–U+04FF of the NetSurf built-in font |
| uACPI (via PureC-OS-ACPI) | 6.1.0 (interpreter) | Apache-2.0 / MIT-class | `acpi/AML/uACPI/` | Kernel (`acpi.ko`) | `/lib/modules/acpi.*` | Interpreter integrated; AML executor path WIP |

---