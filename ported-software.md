# Ported Software From PureC OS

Third-party software ported to PureC OS: upstream version, license of the
upstream project, and how complete the port is. "Ported" means the port is
done and works in the VM; "Partial" lists what is still missing.

## Overview

| Software | Version | License | Status |
|---|---|---|---|
| Lua | 5.4.8 | MIT | Ported |
| Vim | 9.2 (patch 1252) | Vim license | Ported (tiny feature set); screen lags behind fast typing |
| MicroPython | ~1.30-preview | MIT | Ported |
| TinyCC | 0.9.28rc | LGPL-2.1 | Ported; rebuilds itself inside the OS |
| GNU Make | 4.4.1 | GPL-3.0-or-later | Ported |
| NASM | 3.02 | BSD-2-Clause | Ported |
| GNU binutils | 2.47 | GPL-3.0-or-later | Ported |
| GCC | 16.2.0 | GPL-3.0-or-later with GCC Runtime Library Exception | Ported: C and C++ (on libc++); builds the kernel inside the OS |
| GMP | 6.3.0 | LGPL-3.0-or-later / GPL-2.0-or-later | Ported (inside GCC) |
| MPFR | 4.2.2 | LGPL-3.0-or-later | Ported (inside GCC) |
| MPC | 1.4.1 | LGPL-3.0-or-later | Ported (inside GCC) |
| LLVM | 23.1.8 | Apache-2.0 WITH LLVM-exception | Partial: built without threads; X86 and AArch64 backends |
| Clang | 23.1.8 | Apache-2.0 WITH LLVM-exception | Ported: C and C++ (on libc++, with exceptions) |
| LLD | 23.1.8 | Apache-2.0 WITH LLVM-exception | Ported |
| libc++, libc++abi, libunwind | 23.1.4 | Apache-2.0 WITH LLVM-exception | Ported |
| CPython | 3.14.10 | PSF-2.0 | Ported (static, 83 built-in modules); no shared modules, no pip |
| SQLite | 3.55.0 | Public domain | Ported |
| libffi | 3.8.3 | MIT | Ported |
| Wayland (libwayland) | 1.26.0 | MIT | Ported |
| OpenSSL | 4.1.1 | Apache-2.0 | Ported; AVX code paths off |
| wolfSSL | 5.9.4 | GPL-2.0 / GPL-3.0 or commercial | Ported (library) |
| curl | 8.24.0-DEV | curl (MIT-style) | Partial: IPv4 only |
| Git | 2.56.1 | GPL-2.0 | Ported; HTTPS clone works |
| Qt 6 (qtbase) | 6.12.0 | LGPL-3.0 / commercial | Partial: static build only, not verified in the guest |
| SDL2 | 2.33.0 | zlib | Partial: software rendering only |
| ICU | 78.3 | Unicode-3.0 | Ported (shared library, not packaged) |
| HarfBuzz | 10.2.0 | MIT | Ported (shared library, not packaged) |
| FreeType | 2.13.3 | FTL / GPL-2.0 | Ported (shared library, not packaged) |
| Fontconfig | 2.17.1 | MIT-style | Ported (shared library, not packaged) |
| libwebp | 1.6.0 | BSD-3-Clause | Ported (shared library, not packaged) |
| libavif | 1.4.2 | BSD-2-Clause | Ported (shared library, not packaged) |
| dav1d | 1.5.4 | BSD-2-Clause | Ported (shared library, not packaged) |
| Opus | 1.6.1 | BSD-3-Clause | Ported (shared library, not packaged) |
| zstd | 1.6.0 | BSD-3-Clause / GPL-2.0 | Ported (shared library, not packaged) |
| brotli | 1.2.1 | MIT | Ported (shared library, not packaged) |
| nghttp2 | 1.71.0 | MIT | Ported (shared library, not packaged) |
| libpsl | 0.23.3 | MIT | Ported (shared library, not packaged) |
| simdutf | 9.5.0 | Apache-2.0 / MIT | Ported (shared library, not packaged) |
| FFmpeg | 9.1 | GPL-2.0-or-later (as built) | Ported: `ffmpeg`, `ffprobe`, `ffplay` and shared libav*; no HTTPS, no external encoders (x264, x265), no AVX |
| Chocolate Doom | 3.1.1 | GPL-2.0 | Partial: no netplay |
| Freedoom | 0.13.0 | BSD-3-Clause | Ported (data) |
| doomgeneric | unspecified | GPL-2.0 | Partial: fallback driver, not shipped |
| NetSurf | no release tag | GPL-2.0 | Ported |
| NetSurf libraries (libcss, libdom, libhubbub, libparserutils, libwapcaplet, libnsgif, libnsbmp, libnsutils, libnslog, libnsfb, libutf8proc) | pinned | MIT | Ported |
| zlib | 1.3.1 | zlib | Ported |
| libpng | 1.6.47 | libpng | Ported |
| libjpeg-turbo | 2.1.5.1 | BSD / IJG / zlib | Partial: no SIMD |
| expat | 2.6.4 | MIT | Ported |
| GNU Unifont (glyph data) | 16.0.01 | GPL-2.0-or-later with font exception / OFL-1.1 | Ported (data) |
| uACPI | 6.1.0 | Apache-2.0 / MIT-class | Partial: AML executor path in progress |

---