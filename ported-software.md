# Ported Software From PureC OS

This document enumerates the third-party software that has been ported to
PureC OS, the location of its sources in-tree, the upstream origin and version,
the scope of each port, and its integration status. It is intended to give
contributors a factual starting point without requiring reverse-engineering of
the build system.

## Conventions

- All paths are relative to the repository root unless stated otherwise.
- "Kernel" means compiled into the kernel image or as a loadable module
  (`bin/modules/*.ko`); "userspace" means a Ring-3 ELF program or static
  library.
- Shipping status refers to `assets/manifest.txt` (the authoritative install
  manifest consumed by `mk/gen_assets.py`).
- Third-party sources are generally kept in organization-managed forks
  (`github.com/PureC-OS/*`) rather than patched in place, so upstream trees
  stay recordable and diffs remain auditable.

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

## Lua 5.4

- **Location**: `programs/PureC-OS-Core-Programs/lua/` (complete vendored tree, only such location
  in the repo).
- **Upstream**: Lua 5.4.8, <https://www.lua.org/ftp/lua-5.4.8.tar.gz> (MIT).
  Version is cross-checked in `lua.h`
  (`LUA_VERSION_MAJOR "5"`, `LUA_VERSION_MINOR "4"`, `LUA_VERSION_RELEASE "8"`).
- **Scope**: The full interpreter — Lua core plus the `base`, `package`,
  `coroutine`, `table`, `io`, `os` (partial), `string`, `utf8`, and `debug`
  libraries, including the standalone REPL (`lua.c`).
- **PureC-specific glue**:
  - `linit-purec.c` — custom library initialization.
  - `purec_lua_readline.[ch]` — REPL line-editing shim; the PureC terminal
    echoes input itself, so the stock readline behavior is adapted via a
    `-include` override in `programs/PureC-OS-Core-Programs/Makefile`.
- **Deliberate limitations**: the `math` library (`lmathlib.c`) is excluded in
  v1 because it requires a complete libm. libm has since landed
  (`src/libc/libm.c`, x87 implementation); re-enabling `math` is the next step
  (see v2 roadmap in `programs/PureC-OS-Core-Programs/lua/README.md`).
- **Graceful degradation**: `io.popen`, `io.tmpfile`, `os.execute`, and
  `os.tmpname` return errors instead of performing the operation.
- **Build**: `mk/main.mk` → `programs` → `programs/PureC-OS-Core-Programs/Makefile`
  (`LUA_SOURCES` / `LUA_OBJECTS`). Built with `-DLUA_ANSI`, without
  `LUA_USE_POSIX`/`LUA_USE_DLOPEN`. Linked as a static Ring-3 ELF
  (`crt0.o + libpurec.a`, `linker-userspace.ld`) → `bin/programs/lua`.
- **Ships as**: package `lua` from the Trusted registry (not in the base `assets/manifest.txt`); installs to `/usr/bin/lua`.
- **Verification**: REPL exercised live on the PureC Terminal, including
  `os.exit()`.

## Vim

- **Location**: sources are an external checkout in `vim/` (not patched);
  everything PureC-specific lives in `mk/vim/`: `auto/config.h` (hand-written
  replacement for `configure`), `auto/osdef.h` (empty), `auto/pathdef.c`,
  `purec_compat.c`, plus `rootfs/etc/vimrc` (system vimrc).
- **Scope**: `FEAT_TINY` with the builtin `xterm` termcap (no terminfo or
  curses library: `HAVE_TGETENT` is not defined). `TERM=xterm` is set by
  `terminal` and `sh`.
- **Build**: `programs/PureC-OS-Core-Programs/Makefile` (`VIM_SOURCES`), enabled when
  `vim/src/vim.h` exists; compiled without `-g` (~1.8 MB ELF) → `bin/programs/vim`.
- **Needs from the OS**: ANSI/VT console parser (`src/drivers/display/console_vt.c`),
  kernel tty (`src/kernel/tty/`, `SYS_TTY_READ/IOCTL`, `SYS_POLL`), libc
  `termios`/`ioctl`/`poll`/`select` (`src/libc/tty.c`), `bsearch`, `chmod`, `rmdir`.
- **Verification**: the same sources and `config.h` build and run on a Linux
  host; the output Vim produces in a pty was fed through `console_vt` and
  matched against the `pyte` terminal emulator on 8 editing scenarios
  (scrolling, paging, line insert/delete, search, visual mode, undo). On PureC
  OS it runs in VirtualBox and on real hardware: full edit → `make` → `tcc`
  cycle in `/root/work`.
- **Known issue**: the screen lags behind input — keystrokes are applied, but
  the redraw catches up with a visible delay when typing fast.
- **Known gaps**: no alternate screen (`?1049`), no `SIGWINCH`, no Ctrl-C
  signal in raw mode, no `:!` / shell integration verified, no syntax
  highlighting or `:help` (tiny build, no runtime files).

## MicroPython

- **Location**: `programs/PureC-OS-Core-Programs/micropython/` — vendored MicroPython core
  (`py/`, ~211 files including `vm.c`, `compile.c`, `emitnative.c`),
  `shared/runtime/pyexec.c`, `shared/readline`, and minimal `extmod` headers.
- **Upstream**: MicroPython, roughly **1.30-preview**
  (`py/mpconfig.h`: `MICROPY_VERSION_MAJOR 1`, `MICROPY_VERSION_MINOR 30`;
  version string carries a `-preview` suffix), (MIT).
- **Scope**: REPL plus script-from-argument execution. Port layer is in-house:
  `mpconfigport.h` (256 KiB heap, **no floating point** — same posture as Lua
  v1), `mphalport.[ch]`, `main.c`, own Makefile with the upstream qstr
  generation pipeline preserved.
- **Build**: `mk/main.mk` → `programs` → `make -C programs/PureC-OS-Core-Programs/micropython`
  (cross toolchain `x86_64-elf-gcc`); links `crt0.o + libpurec.a` via
  `linker-userspace.ld`.
- **Ships as**: package `micropython` from the Trusted registry (not in the base manifest); installs to `/usr/bin/micropython`.
- **Verification**: `fact(10) == 3628800` verified on host; boot smoke PASS
  (CHANGELOG V1.2.27).

## TinyCC (PureC-TCC)

- **Location**: `tcc/` — full TinyCC tree (x86_64/i386/ARM/RISC-V backends,
  preprocessor, driver). Fork: `https://github.com/PureC-OS/PureC-TCC.git`
  (branch `main`).
- **Upstream**: TinyCC **0.9.28rc** (recorded in `tcc/VERSION` and pinned in
  `mk/tcc/config.h`, with `TCCDIR "/lib/tcc"`).
- **Scope**: full compiler driver for the **x86_64/PureC target only**
  (`-DTCC_TARGET_X86_64 -DTCC_TARGET_PUREC`). Two upstream-style patches are
  applied at build time and are tracked in `mk/tcc/`:
  - `purec-target.patch` — adds `TARGETOS_PureC`, PureC crt linkage
    (`crt0.o`, `libpurec`, no `crtn.o`).
  - `purec-static.patch` — forces `static_link = 1`, since the PureC loader
    has no INTERP/PLT/GOT support.
  The `libtcc1.a` runtime (7 objects from `tcc/lib`) is built into `/lib/tcc`.
  `tcc/libtcc.c.orig` preserves the pre-patch source for diffing.
- **Build**: compiled by `programs/PureC-OS-Core-Programs/Makefile` into `bin/programs/tcc`;
  fetched as one of the setup-time subprojects (`tcc-fetch` via `purec.py`,
  see root `README.md`).
- **Ships as**: package `tcc` from the Trusted registry (not in the base manifest), providing `/usr/bin/tcc` plus `/lib/tcc/libtcc1.a` and run-time
  headers under `/lib/tcc/include/`.
- **Verification**: compiles files without errors; compile-and-run from the OS
  shell works (CHANGELOG: "TCC finally works", and the `libtcc1.a` runtime fix
  in V1.2.24/26).
- **Self-hosting (verified in the VM)**: curl downloaded 21 TinyCC source files
  (1,208,412 bytes) from the `PureC-OS/PureC-TCC` fork over HTTPS into
  `/work/tcc`; the OS's own `tcc` built them into `/work/tcc2`
  (`tcc version 0.9.28rc`); `tcc2` compiled `ex1.c` ("Hello World") and
  rebuilt `tcc.c` into `/work/tcc3` of the same size. The command is
  `tcc -DTCC_TARGET_X86_64 -DTCC_TARGET_PUREC -I/work/tcc -o /work/tcc2 /work/tcc/tcc.c`
  with `mk/tcc/config.h` next to the sources. Not yet done inside the OS:
  building `libtcc1.a` and `/lib/tcc/include` from the downloaded sources
  (they still come from the host build).
  Requirements this exposed in the hosted libc headers: `stdint.h` must exist,
  and headers included through `../` need classic include guards (TinyCC
  compares `#pragma once` files by path string).

## SDL2

- **Location**: `SDL/` — full SDL2 source tree on branch `purec-sdl2` of
  fork `https://github.com/PureC-OS/SDL.git`.
- **Upstream**: SDL2 **2.33.0** (`SDL/include/SDL_version.h`;
  `configure.ac` sets MICRO=0), zlib license.
- **Scope**: the library, not all of it — build
  (`src/libsdl2/Makefile`) compiles `src/render/software` plus
  dummy audio/haptic/joystick/sensors/loadso/filesystem backends.
  **Software rendering only**; no OpenGL, no threads, single window, no
  resize, no stereo audio (documented in CHANGELOG V1.2.28).
- **New PureC backends** (added in-tree):
  - `SDL/src/video/purec/SDL_purecvideo.[ch]` — an SDL window maps to a
    PureGUI window; surfaces are presented via `pg_window_blit` on syscall
    `SYS_FB_BLIT` (157).
  - `SDL/src/audio/purec/SDL_purecaudio.[ch]` — output over `pa_stream`,
    22050 Hz mono 16-bit.
  - `SDL/src/timer/purec/SDL_systimer.c` — purec timer backend.
  - `SDL_config_purec.h` integration header; `SDL_DYNAMIC_API` disabled.
- **Build**: `mk/main.mk` target `sdl2` → `make -C src/libsdl2`; the target is
  skipped automatically if `SDL/src/SDL.c` is absent.
- **Outputs**: `bin/lib/libSDL2.a` and a test program (`src/libsdl2/sdltest/`).
- **Ships as**: not shipped (no entry in `assets/manifest.txt` or the Trusted registry).

## SDL2_mixer (compatibility shim)

- **Location**: `src/libsdl2_mixer/` (`mixer.c`, `SDL_mixer.h`, `Makefile`).
- **Origin**: **not** an upstream port. This is an in-house compatibility
  layer (~25 API functions) providing sound channels with panning,
  post-processing hooks, and a music hook wired to the built-in OPL emulator.
- **Not supported**: MIDI/Ogg/MP3 file playback (no upstream SDL_mixer code is
  vendored).
- **Outputs**: `bin/lib/libSDL2_mixer.a`; consumed by the chocolate-doom link.

## Chocolate Doom

- **Location**: fork checkout at `chocolate-doom/`
  (`https://github.com/PureC-OS/chocolate-doom.git`, branch `master`); port
  build hooks in `src/chocolate/` (`Makefile` + generated `config.h`).
- **Upstream**: Chocolate Doom **3.1.1** (`configure.ac`), GPL-2.0.
- **Scope**: the **Doom** game only. `CHOC_SOURCES` in `src/chocolate/Makefile`
  selects `src/doom/*.c` plus the system/textscreen/opl/pcsound layers
  (textscreen minus `txt_fileselect.c`); the Heretic/Hexen/Strife ports are
  not built.
- **Code changes**: windowed by default (`fullscreen = false`, 960×720 window
  in the fork's `src/i_video.c`). Networking is disabled via
  `-DDISABLE_SDL2NET=1`.
- **Build**: `mk/main.mk` `programs` → `make -C src/chocolate` (depends on
  `sdl2`); links `libSDL2_mixer.a libSDL2.a libpureaudio.a libpg.a libvb.a
  libpurec.a` → `bin/programs/chocolate-doom`. Skipped if the fork checkout or
  `libSDL2.a` is missing.
- **Ships as**: pkg `doom` (1.1.0) in the Trusted registry, together with the
  Freedoom Phase 1 IWAD; included in the Test-DIST package profile.
- **Verification**: playable in VirtualBox and on real hardware (three
  machines, V2.1.0).

## Freedoom

- **Location**: fork checkout at `freedoom/`
  (`https://github.com/PureC-OS/freedoom.git`); the shipped artifact is the
  prebuilt WAD at `assets/doom/freedoom1.wad`.
- **Upstream**: Freedoom **0.13.0** (recorded in `freedoom/NEWS.adoc`),
  BSD-3-Clause. Freedoom is **game data, not a program** — levels, artwork,
  sounds, and music usable as a libre IWAD for Doom-compatible engines.
- **Ships as**: inside pkg `doom` (Phase 1 data, ~28.8 MB).
- **Provenance note**: the WAD under `assets/doom/` is not regenerated by any
  tracked build script; it is assumed to be built from the `freedoom/` tree
  out-of-band. Contributors updating the WAD should state the source revision
  in the commit message.

## doomgeneric (fallback driver)

- **Location**: port layer at `src/doom/` — `doomgeneric_purec.c` (video via a
  PureGUI window + key queue; default IWAD `/usr/share/doom/doom1.wad`),
  `i_purecsound.c`, `Makefile`, `include/` (only `SDL_mixer.h`).
- **Upstream**: [doomgeneric](https://github.com/ozkl/doomgeneric), expected
  as a clone at repo root `doomgeneric/` (recorded in `src/doom/Makefile`).
- **Status**: **built but not shipped** (`mk/main.mk` target `doomgeneric` →
  `bin/programs/doomgeneric`; absent from the manifest). Its role is to serve
  as the SDL-independent fallback Doom path (CHANGELOG V1.2.28). The build
  target currently skips with "doomgeneric sources not found" — the clone is
  **not** fetched by `purec.py` at the time of writing; confirm the intended
  source of the checkout before building this target.

## wolfSSL

- **Location**: `wolfssl/` — full upstream tree via fork
  `https://github.com/PureC-OS/wolfssl.git`.
- **Upstream**: wolfSSL **5.9.4** (`wolfssl/wolfssl/version.h`), dual
  GPLv2/GPLv3 or commercial licensing.
- **Scope**: "phase 1" wolfCrypt subset with a dedicated PureC `Makefile`
  replacing the autotools flow. Shared sources include aes, chacha,
  chacha20_poly1305, poly1305, cmac, hash, hmac, kdf, sha/sha256/sha512.
  The userspace build additionally compiles asn/ecc/rsa/signature/sp_int.
- **PureC glue**: `wolfssl/purec/` — `user_settings.h` (and
  `user_settings_host.h`) supplied via `-DWOLFSSL_USER_SETTINGS`,
  `memory_{host,kernel,userspace}.c`, `seed_purec.c`, `snprintf_purec.c`.
- **Build**: `mk/main.mk` `kernel` target runs `make -C wolfssl module lib`
  (dedicated `make wolf` target; host self-test via `make test-wolfcrypt`).
- **Outputs**: `bin/lib/libwolf.a` (Ring 3) and the kernel-module triple
  `bin/modules/wolf.{elf,ko,so}`. The module is staged into `/lib/modules`.
- **Userspace TLS build** (`WOLF_PUREC_TLS` block in `user_settings.h`, not
  used by the kernel module): TLS 1.2/1.3 client (`ssl.c`, `internal.c`,
  `keys.c`, `tls.c`, `tls13.c`, `wolfio.c`), ECDHE and RSA, AES-GCM,
  ChaCha20-Poly1305, SNI, ALPN, plus what curl's wolfSSL backend needs:
  `OPENSSL_EXTRA`, `HAVE_EX_DATA`, session cache, file system access (CA
  bundle loading), built-in socket I/O, `logging.c` and `pkcs12.c`.
  `wc_port.c` is built with renamed `gmtime`/`gmtime_r` so the hosted libc
  versions are used.
- **Status**: the kernel module still builds but has no consumer. The
  userspace library is used by `/usr/bin/httpsget` (the first consumer, which
  installs its own I/O callbacks), by curl (TLS backend) and, through curl, by
  NetSurf. Verified in the VM: TLS 1.3 handshakes with certificate chain
  verification against `/etc/ssl/cert.pem` (118 root certificates).

## curl

- **Location**: `curl/` (git submodule, `https://curl.se/` tree); PureC build
  configuration in `mk/curl/` (`curl_config.h`, `list.mk`).
- **Upstream**: curl **8.24.0-DEV** (`curl/include/curl/curlver.h`), curl
  license (MIT-style).
- **Scope**: the full `curl` tool and `libcurl` for HTTP, HTTPS and `file:`
  with proxy support, cookies, MIME/form API, IPv4 only. TLS backend:
  wolfSSL (`USE_WOLFSSL`), CA bundle `/etc/ssl/cert.pem`. FTP, SMTP, IMAP,
  POP3, LDAP, DICT, GOPHER, TELNET, TFTP, RTSP, SMB, MQTT, NTLM, Kerberos and
  HTTP/3 are disabled in `curl_config.h`. gzip decoding uses zlib
  (`-DHAVE_LIBZ`) when `netsurf-libs/zlib` has been fetched.
- **Build**: `programs/PureC-OS-Core-Programs/Makefile` builds `bin/programs/curl` (skipped when
  `curl/lib/curl_setup.h` is absent). Source lists come from curl's own
  `Makefile.inc` through `mk/curl/list.mk`, minus the Windows/OpenSSL/other-
  backend files. The library objects are also archived as
  `bin/ns-stage/lib/libcurl.a` for NetSurf (`make -C mk/netsurf curl`).
- **Ships as**: `/usr/bin/curl` in the base manifest (`required = 1`); the CA bundle is
  `/etc/ssl/cert.pem`.
- **Verification (VM)**: `curl https://google.com`, `curl -I` and plain HTTP
  work; curl was used inside the OS to download the TinyCC sources (see
  TinyCC). Name resolution goes through `getaddrinfo` (one IPv4 address) and the
  `SYS_DNS_RESOLVE` syscall; the threaded resolver is not usable because
  `pthread_create` is a stub returning `EAGAIN`.
- **Configuration pitfalls**: do not define `CURL_CA_PATH` (curl treats it as
  a directory and certificate loading fails with error 77), do not define
  `CURL_DISABLE_PROXY` (NetSurf calls `CURLOPT_PROXY` with NULL on every
  request and the request fails before it is sent), and define feature macros
  only when enabled (curl tests them with `#ifdef`).

## NetSurf

- **Location**: `netsurf/` (git submodule, upstream NetSurf tree); PureC glue
  in `mk/netsurf/`.
- **Upstream**: NetSurf from the upstream git head (no release tag); GPL-2.0.
- **Scope**: the **framebuffer** frontend (internal bitmap font, no FreeType),
  JavaScript (Duktape) disabled, libcurl as the fetcher, PNG/JPEG/GIF/BMP
  decoders, libdom with the expat XML binding. SVG, WebP, JPEG XL, PDF export
  and libnspsl are off.
- **PureC glue** (`mk/netsurf/`):
  - `libnsfb/purec.c` — a new `libnsfb` surface that draws into a PureC GUI
    window (`pg_window_center`, `pg_window_blit`, `pg_window_poll_event`) and
    translates keys, mouse, wheel, close and window resize into `libnsfb`
    events. `patch-libnsfb.sh` copies it into `netsurf-libs/libnsfb` and adds
    `NSFB_SURFACE_PUREC`.
  - `netsurf.ld`, `ns_start.c` — linker script with `__init_array_*` and a
    `main` wrapper that runs constructors (`libnsfb` registers surfaces from
    constructors); `libnsfb` is linked with `--whole-archive`.
  - `gen-glyph-data.py` — extends the built-in NetSurf font with the Cyrillic
    block from GNU Unifont without modifying the submodule.
  - `Choices` — default options (`ca_bundle:/etc/ssl/cert.pem`, 900x650
    window).
- **Build**: `./mk/netsurf/fetch.sh` once (downloads the libraries into
  `netsurf-libs/`), then `make -C mk/netsurf browser`. This runs, in order:
  `deps` (zlib, libpng, libjpeg, expat, libcurl into `bin/ns-stage`),
  `build-libs.sh` (NetSurf libraries through their buildsystem),
  `build-netsurf.sh` (NetSurf core with its own Makefile and our
  cross-compiler; its final link step is not used) and a manual `ld` link into
  `bin/programs/netsurf` (about 4.5 MB).
- **Ships as**: not shipped (no entry in `assets/manifest.txt` or the Trusted registry); the resource layout below is what a package would install:
  `/usr/local/share/netsurf/`
  (`Messages`, `default.css`, `internal.css`, `quirks.css`, `adblock.css`,
  `welcome.html`, `credits.html`, `licence.html`, `netsurf.png`,
  `favicon.png`, `Choices`). Resource files reach the system through the
  installer, so a changed manifest needs a reinstall.
- **Verification (VM)**: HTTPS pages load; `en.wikipedia.org/wiki/Main_Page`
  in about 1.7 s with a JPEG, tables, colors and links; Cyrillic text renders
  (regular, bold, italic); the window can be maximized and the page re-lays
  out. Exit with `Esc` while the window has focus.
- **Known limitations**: no JavaScript; no SVG (`libsvgtiny` is fetched but
  not built), so logos and icons on many sites are empty boxes; glyphs only
  for Latin and Cyrillic (other scripts show boxes; CJK would need FreeType);
  `libcss` has no CSS custom properties (`var(--x)`), so sites built on them
  such as GitHub lose their layout; `regcomp`/`regexec` in the libc are
  stubs (only "save page complete" uses regex). A URL must be typed after
  clicking the address bar (keys go to the focused widget); `netsurf <url>`
  from a shell avoids that.
- **Performance note**: the first run was unusable because the old hosted
  `malloc`/`free` were O(n) and O(n^2); the allocator in `src/libc/malloc.c`
  replaced them (this speeds up every program).

## NetSurf support libraries

- **Location**: sources are fetched, not committed: `mk/netsurf/fetch.sh`
  clones them into `netsurf-libs/` (listed in `.gitignore`); revisions are
  recorded in `mk/netsurf/versions.txt`. Build outputs go to `bin/ns-stage`
  (`lib/`, `include/`, `lib/pkgconfig/`), the same layout the NetSurf build
  expects from an installed prefix.
- **NetSurf's own libraries** (git://git.netsurf-browser.org, MIT): libwapcaplet,
  libparserutils (built with `-DWITHOUT_ICONV_FILTER`), libhubbub, libcss,
  libdom, libnsgif, libnsbmp, libnsutils, libnslog, libnsfb, libutf8proc,
  built by `mk/netsurf/build-libs.sh` with their `netsurf-buildsystem`.
  `libnspsl` and `libsvgtiny` are fetched but not built.
- **Third-party libraries** built by `mk/netsurf/Makefile`: zlib 1.3.1,
  libpng 1.6.47 (`PNG_INTEL_SSE_OPT=0`, prebuilt `pnglibconf.h`),
  libjpeg-turbo **2.1.5.1** (single 8-bit precision, no SIMD; the 3.x series
  builds 8/12/16-bit variants through CMake and was not used), expat 2.6.4
  (`mk/netsurf/expat/expat_config.h`, configured to read entropy from
  `/dev/urandom`).
- **libc support added for these ports**: `iconv`, `pread`/`pwrite`,
  `scandir`/`alphasort`, `dirfd`, `fstatat`, `unlinkat`, `strchrnul`, regex
  stubs and the headers `iconv.h`, `stdint.h`, `limits.h`, `endian.h`,
  `regex.h`, `sys/param.h`, `sys/un.h` (see `CHANGELOG.md`).

## ACPI (PureC-OS-ACPI with the uACPI Interpreter)

- **Location**: `acpi/` — subproject `https://github.com/PureC-OS/PureC-OS-ACPI.git`;
  the third-party AML interpreter is nested at `acpi/AML/uACPI/`.
- **Upstream**: [uACPI](https://github.com/uACPI/uACPI), tag **6.1.0**
  (fetched by `purec.py` as "PureC-OS-UACPI"; presence check
  `acpi/AML/uACPI/source`).
- **Scope**: RSDP/XSDT/FADT parsing, `SCI_EN`, a minimal `_S5` parser with S5
  shutdown and reboot (ResetReg/KBC/CF9/triple-fault), MADT parsing, and
  battery information (`_BIF/_BIX/_BST`).
- **Limitation**: dynamic object evaluation still returns unknown values —
  the full AML executor path through uACPI is the declared next step.
- **Integration**: compiled into the kernel (`src/kernel/Makefile`, kernel
  CFLAGS) and as the relocatable module `acpi.{elf,ko}`; initialized from
  `src/drivers/power/power.c` (`power_init()`).
- **Ships as**: boot module (`/lib/modules/acpi.*`).
- **Status**: working for static tables; AML dynamic evaluation WIP.

---

## GNU Make

- **Location**: unpacked upstream tarball at `gnumake/` (not tracked by git,
  like the other third-party checkouts); port build hooks in `src/make/`
  (`Makefile`, hand-written `config.h`, `shim.c`).
- **Upstream**: GNU Make **4.4.1**, GPL-3.0-or-later.
- **Scope**: the full `src/*.c` tree except the platform ports (Amiga, DOS,
  VMS, Windows). `glob` and `fnmatch` come from make's bundled `lib/`;
  `find_in_given_path` is provided by `src/make/shim.c`. Disabled: jobserver
  (only `-j1` works until `pselect` exists), `load`, archive (`.a`) members,
  and output sync.
- **Code changes**: none in the upstream sources. Everything lives in
  `src/make/config.h` and `src/make/shim.c`.
- **Process model**: recipes run through `posix_spawn` (`USE_POSIX_SPAWN`)
  and the PureC `sh` (`/usr/bin/sh`, also shipped as `/bin/sh`). This relies on
  the kernel `fork`/`execve`/`waitpid`, pipes, `dup2`, signals and per-process
  working directory added with the process-model rework, plus the libc
  additions in `src/libc/posix.c` (`umask`, `mkstemp`, `getpwnam`, `uname`,
  `getrlimit`, `stpcpy`, `mempcpy`, `asprintf`, `st_ino`/`st_dev`, …).
- **Build**: `mk/main.mk` `programs` → `make -C src/make`; links `libpurefs.a
  libpurec.a` → `bin/programs/make`. Skipped if `gnumake/src/main.c` is
  missing. Standalone target: `make gnumake`.
- **Ships as**: package `make` from the Trusted registry (not in the base manifest).
- **Verification**: tested on VirtualBox; full cycle in `/root/work`: edit in
  Vim, `make` rebuilds by mtime with `tcc`, `make run` starts the result.
  Recipe lines must start
  with a Tab (the bundled `nano` does not insert one; use `printf` or
  `.RECIPEPREFIX`).
- **Limits**: no jobserver or `-j` greater than 1; recipe utilities
  (`rm -f`, `mkdir -p`, `cp`, `mv`, `touch`, `sed`, `grep`) depend on what the
  PureC system programs support.

## NASM

- **Location**: official release tarball unpacked into `nasm/` (git-ignored)
  by `mk/nasm/fetch.sh`, which checks its SHA-256; port build hooks in
  `mk/nasm/Makefile`.
- **Upstream**: NASM **3.02** from nasm.us, BSD-2-Clause. The release tarball
  is used instead of a git checkout because it ships the generated instruction
  tables, so no `autogen.sh` or Perl is needed.
- **Scope**: `nasm` and `ndisasm`. All output formats are built; `elf64` and
  `bin` are the ones verified.
- **Code changes**: none in the upstream sources. The stock `configure` runs
  as a cross build (`--host=x86_64-elf`) with `x86_64-elf-gcc`, linking
  statically against `libpurec.a` and `libpurefs.a`. The only port flag is
  `-D__unix__`: the cross compiler does not define it, and NASM uses it to
  pick Unix path rules. `configure` finds neither `canonicalize_file_name` nor
  `mmap`; NASM works without them. No libc additions were needed.
- **Build**: `./mk/nasm/fetch.sh`, then `make -C mk/nasm` (also part of
  `make ports` when `nasm/configure` exists) → `bin/programs/nasm`,
  `bin/programs/ndisasm`. Out-of-tree build directory: `bin/nasm-build`.
- **Ships as**: package `nasm` from the Trusted registry (built by
  `mk/pkg/ports.py --only nasm`), with the `nasm.1` and `ndisasm.1` manual
  pages.
- **Verification**: tested on VirtualBox. `src/arch/x86_64/smp.asm` assembled
  in the OS with `nasm -f elf64` is byte-identical to the host NASM 3.02 output;
  a self-contained hello world ELF built with `nasm -f bin` (no linker, raw
  `fd_write` and `exit` system calls) runs.
- **Purpose**: first tool of the self-hosting chain (NASM, binutils, GCC),
  since all assembly in the kernel is NASM.

## GNU binutils

- **Location**: official release tarball unpacked into `binutils/`
  (git-ignored) by `mk/binutils/fetch.sh` (SHA-256 checked); port build hooks
  in `mk/binutils/Makefile`.
- **Upstream**: GNU binutils **2.47** from ftp.gnu.org, GPL-3.0-or-later.
- **Scope**: `as`, `ld`, `ar`, `ranlib`, `nm`, `objdump`, `objcopy`, `strip`,
  `readelf`, `size`, `strings`, `addr2line`, `c++filt`; target `x86_64-elf`,
  the same as the cross toolchain that builds the kernel. Disabled: NLS,
  plugins, LTO, gdb, gprof, gprofng, sim, gold, libctf, zstd, debuginfod.
- **Code changes**: none in the upstream sources. The stock `configure` runs
  as a cross build (`--host=x86_64-elf --target=x86_64-elf`) through
  `mk/cross/x86_64-purec-gcc`, a wrapper around `x86_64-elf-gcc` that adds the
  libc headers and, when linking, `crt0.o`, `linker-userspace.ld`,
  `libpurefs.a`, `libpurec.a` and libgcc (the top-level binutils configure
  does not pass `LIBS` to its compiler check). libc change: `getopt` and
  `fnmatch` moved out of `compat.c` into their own objects so they do not clash
  with the libiberty copies.
- **Build**: `./mk/binutils/fetch.sh`, then `make -C mk/binutils` (also part of
  `make ports`) → `bin/programs/binutils/`. Build directory:
  `bin/binutils-build`.
- **Ships as**: package `binutils` (built by `mk/pkg/ports.py --only binutils`).
- **Verification**: tested on VirtualBox: a GAS hello world assembled with `as`,
  linked with `ld` and run; a C object linked in the OS by `ld` against
  `crt0.o` and `libpurec.a` runs correctly; `objdump -d` output is correct.
- **Purpose**: second tool of the self-hosting chain (NASM, binutils, GCC).

## GCC

- **Location**: release tarballs unpacked into `gcc/` (git-ignored) by
  `mk/gcc/fetch.sh` (SHA-256 checked); GMP, MPFR and MPC go inside the GCC tree
  (`gcc/gmp`, `gcc/mpfr`, `gcc/mpc`) so they are built for PureC OS together
  with it. Port build hooks in `mk/gcc/Makefile` and `mk/gcc/specs`.
- **Upstream**: GCC **16.2.0**, GMP **6.3.0**, MPFR **4.2.2**, MPC **1.4.1**
  from ftp.gnu.org.
- **Scope**: C and C++ (`--enable-languages=c,c++`). The drivers (`gcc`, also `cc`, and `g++`), `cpp`, `cc1`, `cc1plus` and `collect2`
  (`all-gcc`). The C++ standard library is libc++ (`-lc++ -lc++abi -lunwind`; `libstdc++.a` is a linker group pointing at them), headers in `/usr/include/c++/v1`; libstdc++ is not built. No LTO, plugins, isl, zstd or NLS; no target libraries are
  built, `libgcc.a` comes from the `x86_64-elf-gcc` cross toolchain.
- **Build**: canadian cross, build = host Linux, host = target =
  `x86_64-elf`. C parts are compiled by `mk/cross/x86_64-purec-gcc`; the C++
  parts of the compiler (`cc1` is C++) by `mk/cross/x86_64-purec-g++` (clang++
  with libc++ from `bin/cxx-stage`, built by `mk/cxx/build.sh`). `make -C
  mk/gcc` (also part of `make ports`) → `bin/programs/gcc/`.
- **Code changes**: none in the upstream sources. libc additions made for the
  port: `st_size` is `off_t`, `__DEFINED_FILE` in `stdio.h`, `complex.h` with
  `creal`/`cimag`/`conj`/`cproj`, `sys/param.h` includes `endian.h`.
- **Target integration**: `mk/gcc/specs` makes the driver link with the PureC
  `crt0.o`, `/usr/lib/purec/userspace.ld`, `-static`, `-lpurefs -lpurec` and
  `-lgcc`; `as` and `ld` come from the `binutils` package.
- **Ships as**: package `gcc` 16.2.0-3 (C and C++, depends on `binutils` and `libc-dev`).
- **Verification**: tested on VirtualBox: `gcc --version` reports 16.2.0, and
  `gcc hello.c -o hello && ./hello` (malloc, strcpy, printf, `__GNUC__`)
  compiles, links and runs inside the OS.
- **Limits**: libc headers, `libpurec.a`, `libpurefs.a` and `crt0.o` come from the `libc-dev` package, not from the base image; no LTO or plugins; rebuilding GCC itself inside the OS is not attempted.

## OpenSSL

- **Location**: upstream tree cloned into `openssl/` (git-ignored) by
  `mk/openssl/fetch.sh` at tag `openssl-4.1.1`; port build hooks in
  `mk/openssl/Makefile`, target description in `mk/openssl/purec.conf`.
- **Upstream**: OpenSSL **4.1.1** (`openssl/VERSION.dat`), Apache-2.0.
- **Scope**: the `openssl` command, static `libssl.a` and `libcrypto.a` and the
  headers. Configured with `no-shared no-module no-dso no-async no-ktls
  no-tests no-docs`, prefix `/usr`, `openssldir=/etc/ssl`. TLS 1.3 works.
  x86_64 assembler (perlasm, ELF) is enabled: AES-NI, SHA-NI, PCLMUL,
  `bn_mul_mont`, X25519. OpenSSL turns AVX, AVX2 and AVX-512 off by itself
  because the kernel saves the FPU with `fxsave` and does not enable OSXSAVE
  (no XSAVE support yet).
- **Code changes**: none in the upstream sources; the `purec-x86_64` target is
  supplied through `Configure --config=mk/openssl/purec.conf`, so a version
  bump is a tag change. The libc gained real `alarm`/`setitimer`/`getitimer`
  (kernel syscalls 238 and 239) for `openssl speed`.
- **Build**: `./mk/openssl/fetch.sh`, then `make -C mk/openssl` (also part of
  `make ports` when the clone exists); out-of-tree directory
  `bin/openssl-build`; libraries and headers are staged in `bin/ns-stage`,
  the tool in `bin/programs/openssl`.
- **Ships as**: package `openssl` 4.1.1-1 in the Trusted registry (tool,
  static libraries, headers, `/etc/ssl/openssl.cnf`).
- **Verification**: tested on VirtualBox: `openssl version`, `rand`, `dgst`,
  `speed`, and `s_client` to an HTTPS host negotiates TLSv1.3 and verifies the
  certificate against `/etc/ssl/cert.pem`.

## CPython

- **Location**: upstream tree cloned into `cpython/` (git-ignored) by
  `mk/cpython/fetch.sh` at tag `v3.14.10`; port build hooks in
  `mk/cpython/Makefile` and `mk/cpython/config.site`.
- **Upstream**: CPython **3.14.10**, PSF-2.0. The host needs the same
  `python3.14` for `--with-build-python`.
- **Scope**: static `python3` (`--disable-shared`, `MODULE_BUILDTYPE=static`),
  83 built-in extension modules and the pure-Python standard library in
  `/usr/lib/python3.14`. Built: `_io`, `posix`, `_posixsubprocess`, `select`,
  `_socket`, `_thread`, `math`, `_decimal`, `_json`, `_pickle`, `pyexpat`,
  hashlib (HACL*), `_sqlite3` and others. Missing for now: `zlib`, `_ssl`,
  `_hashlib`, `_ctypes`, `_bz2`, `_lzma`, `readline`, `_curses`, `_uuid`,
  `grp`, `_multiprocessing`; no `pip` (`--without-ensurepip`).
- **Code changes**: none in the upstream sources. `configure` runs with
  `--host=x86_64-pc-linux-musl` (CPython refuses unknown cross hosts, so
  `sys.platform` is `linux`), `PKG_CONFIG=/bin/false` so host libraries are
  not picked up, `--with-libm=no`, and the static wrapper
  `mk/cross/x86_64-purec-gcc`. The libc gained `syslog` facilities and
  `setlogmask`, `struct flock` with `F_GETLK`/`F_SETLK`/`F_SETLKW` (no-op: the
  kernel has no record locks yet), `AT_EACCESS`, `AT_SYMLINK_FOLLOW`,
  `WSTOPSIG`, `RLIM_NLIMITS`, `clock_getres`, and empty `libm.a`,
  `libpthread.a`, `libdl.a`, `librt.a`, `libutil.a` (as in musl).
- **Build**: `./mk/cpython/fetch.sh`, `make -C mk/sqlite`, then
  `make -C mk/cpython install`; out-of-tree directory `bin/cpython-build`,
  staged into `bin/cpython-stage`.
- **Verification**: tested on VirtualBox: `sys.version`, `json`, `re`, `math`,
  `datetime`, `decimal`, `hashlib` (SHA-256 matches the host), `threading`,
  `subprocess`; the kernel's `make kernel CROSS=` inside the OS runs
  `ksyms.py` (4231 symbols) and `build_db.py` with it.

## SQLite

- **Location**: amalgamation unpacked into `sqlite/` (git-ignored) by
  `mk/sqlite/fetch.sh`, which checks the SHA3-256 published on sqlite.org;
  build in `mk/sqlite/Makefile`.
- **Upstream**: SQLite **3.55.0**, public domain.
- **Scope**: static `libsqlite3.a` with headers in `bin/sqlite-stage` and the
  `sqlite3` shell in `bin/programs/sqlite3`. Options:
  `SQLITE_THREADSAFE=1`, `SQLITE_OMIT_LOAD_EXTENSION`,
  `SQLITE_MAX_MMAP_SIZE=0`, FTS5, JSON and math functions.
- **Code changes**: none in the upstream sources. The libc gained
  `fchown` and `getrusage` (both stubs for now), `struct rusage` and
  `memory.h`. File locking relies on the no-op `F_SETLK`, so concurrent
  writers to one database are not safe yet.
- **Verification**: tested on VirtualBox: the shell queries a database, the
  Python `sqlite3` module creates, writes and reads a table.

## libc-dev

- **Location**: sources are the in-house libc, `programs/PureC-OS-Core-Programs/libc/`.
- **Scope**: package `libc-dev` 2.1.0-1 carries the full hosted headers,
  `libpurec.a`, `libpurefs.a` and `crt0.o` so that `gcc` and `g++` can compile
  and link programs inside the OS. The `gcc` package depends on it.

## Build and Fetch Map

The top-level `Makefile` includes `mk/main.mk`. Relevant targets:

| Package | Target | Skipped when |
|---|---|---|
| Lua, MicroPython, TCC, Chocolate Doom, GNU Make | `make programs` | Sources missing |
| NASM | `./mk/nasm/fetch.sh`, then `make -C mk/nasm` (or `make ports`) | `nasm/configure` absent |
| GNU binutils | `./mk/binutils/fetch.sh`, then `make -C mk/binutils` (or `make ports`) | `binutils/configure` absent |
| GCC | `./mk/gcc/fetch.sh`, then `make -C mk/gcc` (or `make ports`; needs `bin/cxx-stage`) | `gcc/configure` absent |
| OpenSSL | `./mk/openssl/fetch.sh`, then `make -C mk/openssl` (or `make ports`) | `openssl/Configure` absent |
| SDL2 | `make sdl2` | `SDL/src/SDL.c` absent |
| doomgeneric | `make doomgeneric` | `doomgeneric/` (external clone) absent |
| wolfSSL | `make wolf` / `kernel` | `wolfssl/` absent |
| curl | `make programs` (`programs/PureC-OS-Core-Programs/Makefile`) | `curl/lib/curl_setup.h` absent |
| NetSurf and its libraries | `./mk/netsurf/fetch.sh`, then `make -C mk/netsurf browser` | `netsurf-libs/` not fetched (not part of `make all`) |
| ACPI | `kernel` | Subproject absent |
| Host tests | none working: `tests/` was removed, so the `test-*` targets in `mk/main.mk` (including `test-accounts`, `test-hdrbg`) point at missing files and fail; only `test-wolfcrypt` builds from `wolfssl/` | — |

Sources fetched by `./purec.py setup` (see `purec.py`, `REPOS` list):
wolfssl, libxcrypt, PureC-OS-ACPI, uACPI, PureC-TCC and PureC-OS-Userspace
(the `REPOS` list in `purec.py`).

The NetSurf libraries, zlib, libpng, libjpeg-turbo, expat and the Unifont data
are fetched by `mk/netsurf/fetch.sh` (git:// for the NetSurf libraries,
GitHub for the rest), not by `purec.py`; the clones are git-ignored and their
revisions are recorded in `mk/netsurf/versions.txt`. `curl/` and `netsurf/`
are submodules.

**SDL, Chocolate Doom, Freedoom, and doomgeneric are not currently in the
`purec.py` fetch list** — they are organization forks expected as plain git
checkouts, and the loops are skipped silently when the directories are
missing. Version pinning for these is read from in-tree files and may drift
as the forks advance; contributors touching them should record the fork
revision explicitly.

## Shipping

Two channels deliver software to a PureC OS system:

1. **Base manifest** `assets/manifest.txt` (consumed by `mk/gen_assets.py` and
   the installer's generic manifest loop in `src/fs/install.c`). Entries with
   `required = 1` are installed by the installer; `required = 0` entries are
   skipped with a warning when missing. Ports that appear here:
   - `/usr/bin/curl` — curl tool (HTTP/HTTPS through wolfSSL); `/etc/ssl/cert.pem`
     is the CA bundle it uses (`required = 0`)
   - `/usr/bin/sh`, `/bin/sh` — the PureC shell (not a third-party port)
   - `/lib/modules/` — `crypt.*`, `acpi.*`, `wolf.*`, `random.*`, `e1000*.so`,
     `pcnet_am79c970a.so`, `ar9285.so`, `ext2.so`, `fat32.so` (kernel modules)
   - `/etc/` — passwd/group/hostname/motd/os-release/shells/fstab and related
     seed data (`rootfs/etc/`)
2. **Packages** `pkg` from the registry in `Trusted/` (`registry.conf` lists
   the repositories, `repository.conf` lists the packages). Packages of
   third-party ports listed there: `binutils`, `gcc` (C and C++), `git`, `lua`, `make`, `micropython`, `nasm`, `openssl`, `tcc`,
   `vim`, `wolfssl` (development files), `doom` (Chocolate Doom + Freedoom); `libc-dev` carries the PureC libc headers and static libraries.

Not shipped by either channel at the moment: SDL2 (`sdltest`; it is linked
statically into `doom`), NetSurf, doomgeneric.

## In-House Projects Often Collated with the Ports

For completeness, the following are **not** third-party ports but are located
adjacent to them and frequently mistaken for them:

- `lang/` (not present in this checkout) — **PureL**, an in-house scripting language implemented in Rust
  (`no_std`, target `x86_64-unknown-none`, linked against
  `userspace/crates/purec`); not shipped by the base manifest or the Trusted registry.
- `libxcrypt/` — **libpurecrypt**, an in-house freestanding cryptography
  library (despite the directory name, this is **not** upstream libxcrypt).
  Implements SHA-512 and `$6$` (SHA512-crypt) password hashing,
  byte-identical to glibc `crypt("$6$")` — sources `src/sha512.c`,
  `src/crypt_sha512.c`, headers `include/sha512.h`, `include/purecrypt.h`,
  host tests in `test/`. Compiled **into the kernel image**
  (`src/kernel/Makefile`, with `-mgeneral-regs-only`) and additionally as the
  relocatable module `crypt.{elf,ko}` plus the static library
  `bin/lib/libpurecrypt.a`. Consumers: `/etc` passwd hashing via
  `programs/PureC-OS-Core-Programs/accounts`, and the entropy driver `src/drivers/random`
  (HDRBG test). Ships as `/lib/modules/crypt.*`.
- `purec-notepad-os/` (not present in this checkout) — in-house C++20 Ring-3 GUI text editor (own syscall
  layer and mini GUI toolkit, no third-party code); ships as
  not shipped by the base manifest or the Trusted registry.
- `src/libsdl2_mixer/` — the in-house SDL2_mixer shim described above.
- `bb/`, `demo/`, `db/`, `rootfs/` are build/config assets (Limine boot
  fragment template, README screenshots, build database, `/etc` seed), not
  software.

Historical status notes for each port live in `CHANGELOG.md` (see the
V1.2.27 and V1.2.28 sections) and in `programs/PureC-OS-Core-Programs/lua/README.md`.
