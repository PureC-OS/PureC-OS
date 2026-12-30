# Ported Software For PureC OS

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
| libc++, libc++abi, libunwind | 23.1.4 | Apache-2.0 WITH LLVM-exception | Ported; shared libraries in the package `libcxx` |
| CPython | 3.14.10 | PSF-2.0 | Ported (static, 83 built-in modules); no shared modules, no pip |
| Rust (`std`) | 1.100.1 | MIT / Apache-2.0 | Partial: static and dynamic programs, cross-compiled from the host (package `rust-std`); no `rustc` inside the OS |
| SQLite | 3.55.0; 3.54.1 (shared) | Public domain | Ported; shared 3.54.1 built without WAL, inside the `ladybird` package |
| libffi | 3.8.3 | MIT | Ported |
| Wayland (libwayland) | 1.26.0 | MIT | Ported |
| OpenSSL | 4.1.1; 3.6.5 (shared) | Apache-2.0 | Ported; AVX code paths off in 4.1.1; shared 3.6.5 inside the `ladybird` package |
| wolfSSL | 5.9.4 | GPL-2.0 / GPL-3.0 or commercial | Ported (library) |
| curl | 8.24.0-DEV; 8.24.0 (shared) | curl (MIT-style) | Partial: IPv4 only; shared libcurl has HTTP/2 and HTTP/3, inside the `ladybird` package |
| Git | 2.56.1 | GPL-2.0 | Ported; HTTPS clone works |
| Qt 6 (qtbase) | 6.12.0 | LGPL-3.0 / commercial | Partial: Core, Gui, Widgets and Concurrent as shared libraries (package `qt6`); no OpenGL, network or printing |
| SDL2 | 2.33.0 | zlib | Partial: software rendering only |
| SDL3 | 3.4.20 | zlib | Partial: gamepad API only for Ladybird, no video or audio (inside the `ladybird` package) |
| Ladybird | b118b540 (2026-12-27) | BSD-2-Clause | Partial: opens sites over HTTPS; heavy pages may not draw, no sound, no JIT, no WebGL (package `ladybird`) |
| ICU | 78.3 | Unicode-3.0 | Ported (shared library, package `icu`) |
| HarfBuzz | 10.2.0 | MIT | Ported (shared library, package `harfbuzz`) |
| FreeType | 2.13.3 | FTL / GPL-2.0 | Ported (shared library, package `freetype`) |
| Fontconfig | 2.17.1 | MIT-style | Ported (shared library, package `fontconfig`) |
| libwebp | 1.6.0 | BSD-3-Clause | Ported (shared library, inside the `ladybird` package) |
| libavif | 1.4.2 | BSD-2-Clause | Ported (shared library, inside the `ladybird` package) |
| dav1d | 1.5.4 | BSD-2-Clause | Ported (shared library, inside the `ladybird` package) |
| Opus | 1.6.1 | BSD-3-Clause | Ported (shared library, inside the `ladybird` package) |
| zstd | 1.6.0 | BSD-3-Clause / GPL-2.0 | Ported (shared library, inside the `ladybird` package) |
| brotli | 1.2.1 | MIT | Ported (shared library, package `brotli`) |
| nghttp2 | 1.71.0 | MIT | Ported (shared library, inside the `ladybird` package) |
| nghttp3 | 1.19.0 | MIT | Ported (shared library, inside the `ladybird` package) |
| ngtcp2 | 1.26.0 | MIT | Ported (shared library, inside the `ladybird` package) |
| libpsl | 0.23.3 | MIT | Ported (shared library, inside the `ladybird` package) |
| simdutf | 9.5.0 | Apache-2.0 / MIT | Ported (shared library, inside the `ladybird` package) |
| fast_float | 8.3.3 | Apache-2.0 / MIT / BSL-1.0 | Ported (headers, not packaged) |
| zmij | 1.2 | MIT | Ported (shared library, inside the `ladybird` package) |
| Wuffs | 0.3.5 | Apache-2.0 / MIT | Partial: source installed for Ladybird, not tested in the guest |
| ncurses | 6.5 | MIT-style | Ported (shared library, not packaged) |
| libedit | 20240808 (3.1) | BSD-3-Clause | Ported (shared library, not packaged) |
| libyuv | 1916 | BSD-3-Clause | Ported (shared library, inside the `ladybird` package) |
| libvpx | 1.16.0 | BSD-3-Clause | Ported (shared library, inside the `ladybird` package) |
| Skia | 148 | BSD-3-Clause | Partial: CPU rendering only, no GL or Vulkan (shared library, inside the `ladybird` package) |
| LLVM libc | e5416942 | Apache-2.0 WITH LLVM-exception | Partial: math headers only, not packaged |
| pdf.js | 6.5.438 | Apache-2.0 | Partial: shipped with Ladybird, not tested in the guest |
| FFmpeg | 9.1 | GPL-2.0-or-later (as built) | Ported: `ffmpeg`, `ffprobe`, `ffplay` and shared libav*, not published; no HTTPS, no external encoders (x264, x265), no AVX. A cut-down build without H.264 and AAC is inside the `ladybird` package |
| Chocolate Doom | 3.1.1 | GPL-2.0 | Partial: no netplay |
| Freedoom | 0.13.0 | BSD-3-Clause | Ported (data) |
| doomgeneric | unspecified | GPL-2.0 | Partial: fallback driver, not shipped |
| Capstone | 5.0.6 | BSD-3-Clause | Ported (inside the notepad): x86 and ARM64 only |
| Ghidra decompiler | 12.2 | Apache-2.0 | Ported (inside the notepad): pseudo-C for x86, x86-64 and ARM64; no DWARF |
| NetSurf | no release tag | GPL-2.0 | Ported |
| NetSurf libraries (libcss, libdom, libhubbub, libparserutils, libwapcaplet, libnsgif, libnsbmp, libnsutils, libnslog, libnsfb, libutf8proc) | pinned | MIT | Ported |
| zlib | 1.3.1; 1.4 (shared) | zlib | Ported; shared 1.4 in the package `zlib` |
| libpng | 1.6.47; 1.6.59 (shared) | libpng | Ported; shared 1.6.59 in the package `libpng` |
| libjpeg-turbo | 2.1.5.1; 3.2.1 (shared) | BSD / IJG / zlib | Ported; static 2.1.5.1 has no SIMD, shared 3.2.1 has it, package `libjpeg-turbo` |
| expat | 2.6.4; 2.11.0 (shared) | MIT | Ported; shared 2.11.0 in the package `expat` |
| GNU Unifont (glyph data) | 16.0.01 | GPL-2.0-or-later with font exception / OFL-1.1 | Ported (data) |
| uACPI | 6.1.0 | Apache-2.0 / MIT-class | Partial: AML executor path in progress |

---