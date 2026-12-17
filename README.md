# PureC OS

<img src="/docs/logo/purec-01-catppuccin-dark.svg" alt="PureC OS Logo" width="256" height="256" style="display: block; margin: 0 auto;" />

PureC OS is a 64-bit operating system written from scratch in C and x86-64 assembly (NASM): SMP kernel, its own libc and dynamic linker, TCP/IP and Wi-Fi, ext2/FAT32, the pkg package manager, and a toolchain (GCC, binutils, NASM) that builds the kernel inside the OS itself.

- Ring-3 user programs (ELF64, dynamic `.so` loading), the PureC shell `sh`, and init with units (`init`, `initctl`, `systemctl`)
- Network: TCP/UDP stack, DHCP client, DNS resolver, NTP client, ICMP ping, network drivers for Intel 82540EM, Intel 82543GC and AMD PCnet-PCI II (Wi-Fi drivers are in development, see [Network Support](#network-support))
- File systems: VFS with ext2, FAT32, tmpfs, devfs, procfs and sysfs; initramfs at boot
- Drivers: VGA text, GOP / VBE / VMware SVGA II framebuffers, PS/2 and USB keyboards and mice, AHCI and ATA PIO storage, Intel HDA audio, ACPI
- USB host controllers: xHCI and EHCI
- 215 working system calls (241 numbered slots, 26 of them removed and empty); the table is `src/arch/x86_64/entry/syscalls/syscall_64.tbl`, see [Syscall Reference](docs/syscalls-reference.md)
- Self-hosting toolchain inside the OS (V2.1.0): GCC 16.2.0 with `g++` on libc++, binutils, NASM, TinyCC, GNU make and git; the kernel itself compiles inside PureC OS. OpenSSL 4.1.1 (TLS 1.3) and curl are available too, see [Porting Guide](https://github.com/pablaofficeal/PureC-OS-Test-DIST/blob/main/ported-software.md) (ports live in the Test-DIST repository)
- Text virtual consoles tty1-tty6 (`vtcon`) with `getty` and login. The desktop, graphical login, terminal, settings, LibGUI and the display server (`videod`) are separate packages installed with `pkg` from the registry in `Trusted/` of the Test-DIST repository
- Scheduler in `src/kernel/sched` (EEVDF-style, per-CPU run queues with load balancing)
- Root file system chosen by `root=UUID=` on the kernel command line (state in `/proc/rootfs`); if it cannot be mounted, `/sbin/emergency` gives a rescue shell that can retry through the `root_retry` system call
- Post-mortem panic system (`src/kernel/postmortem`): `ke_bugcheck` with stop codes, a mini dump kernel, `/proc/crashdump` and `/proc/sysrq-trigger`
- aarch64 port (in development, `src/arch/aarch64`): QEMU `virt`, Limine, ACPI, GICv3 and the generic timer; see [ARM64](#arm64-aarch64)

---

## Software Port

[Porting Guide](https://github.com/pablaofficeal/PureC-OS-Test-DIST/blob/main/ported-software.md) (ports live in the Test-DIST repository)

---

## Network Support

Ethernet, supported in VirtualBox and QEMU:

- Intel Pro 1000 MT Desktop 82540EM (`src/drivers/net/e1000`)
- Intel Pro 1000 T Server 82543GC (`src/drivers/net/82543gc`)
- PCnet-PCI II (Am79C970A) (`src/drivers/net/pcnet`)

Wi-Fi (in development):

- Intel AX201 (`src/drivers/net/iwx`, a port of OpenBSD iwx, with the `iwxctl` utility)
- Atheros AR9285 (`src/drivers/net/ath9k`, a port of Linux ath9k)
- 802.11 association code lives in `src/net/802.11`

---

## Toolschain PureC OS

- Host gcc (GCC) 16.2.1 20260810
- Host g++ 16.2.1 20260810
- nasm 3.02 compiled on Jun 30 2026
- Limine 12.8.0
- VirtualBox Version 7.2.16 r174877
- Cross-Compiler x86_64-elf-gcc (GCC) 15.2.0
- GNU Make 4.4.1

---

## Details about Syscall PureC OS

[Link to Syscall Reference](docs/syscalls-reference.md)

## Details about Drivers PureC OS

[Index of driver documentation](docs/drivers/README.md)

---

## Sources and Related Repositories

Kernel: [PureC-OS](https://github.com/PureC-OS/PureC-OS) (this repository).

External sources are cloned by `./purec.py setup` (the `REPOS` list in `purec.py`). Submodules are listed in `.gitmodules`. This repository holds only the kernel, its drivers and modules, libc and the core command line programs. Ports (vim, curl, tcc, git, gcc, binutils, nasm, openssl, cpython, sqlite, Qt, NetSurf, SDL, Doom, GNU make), the desktop, LibGUI, the display server, `pkg` and the package registry live in [PureC-OS-Test-DIST](https://github.com/pablaofficeal/PureC-OS-Test-DIST) (`PureC-OS-Test-DIST/`), which builds them against this tree.

| Repository | Directory | Purpose |
| ----------------------------------------------------------------------------- | ------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [PureC-OS/PureC-OS-ACPI](https://github.com/PureC-OS/PureC-OS-ACPI) | `acpi/` | ACPI subsystem: RSDP/XSDT/FADT/DSDT tables, `_S5`, shutdown/reboot. Compiled into the kernel image; `bin/modules/acpi.elf` is also built. |
| [PureC-OS/libxcrypt](https://github.com/PureC-OS/libxcrypt) | `libxcrypt/` | libpurecrypt: SHA-512 / `$6$` password hashing (in-house, not upstream libxcrypt). Compiled into the kernel; `bin/modules/crypt.elf` is also built. |

---

## Build Toolschain

<details>
<summary><b>Linux (Ubuntu)</b></summary>

On Ubuntu:

```bash
sudo apt update
sudo apt install make gcc g++ limine nasm
```

If not in the repositories (Old Ubuntu), then need to install `limine` manually.

```bash
sudo apt install xorriso mtools
git clone https://github.com/limine-bootloader/limine.git --branch=v8.x-binary --depth=1
cd limine && make
```

### Installing Cross-Compiler for x86_64

```bash
sudo apt install build-essential bison flex libgmp-dev libmpc-dev libmpfr-dev texinfo

# Download sources

wget https://ftp.gnu.org/gnu/binutils/binutils-2.45.tar.gz
wget https://ftp.gnu.org/gnu/gcc/gcc-15.2.0/gcc-15.2.0.tar.gz

tar -xf binutils-2.45.tar.gz
tar -xf gcc-15.2.0.tar.gz

# Build binutils

mkdir build-binutils && cd build-binutils
../binutils-2.45/configure --target=x86_64-elf --prefix=/usr/local --with-sysroot --disable-nls --disable-werror
make -j$(nproc) && sudo make install
cd ..

# Build GCC

mkdir build-gcc && cd build-gcc
../gcc-15.2.0/configure --target=x86_64-elf --prefix=/usr/local --disable-nls --enable-languages=c,c++ --without-headers
make all-gcc -j$(nproc) && sudo make install-gcc
make all-target-libgcc -j$(nproc) && sudo make install-target-libgcc
```

</details>

<details>
<summary><b>Linux (Fedora)</b></summary>

On Fedora:
```bash
sudo dnf update --refresh
sudo dnf install make gcc g++ limine nasm
```
If not in the repositories (Old Fedora), then need to install `limine` manually.

```bash
sudo dnf install xorriso mtools
git clone https://github.com/limine-bootloader/limine.git --depth=1
cd limine && make
```

### Installing Cross-Compiler for x86_64 Fedora

```bash
sudo dnf install gcc gcc-c++ make bison flex gmp-devel libmpc-devel mpfr-devel texinfo

# Download sources
wget https://ftp.gnu.org/gnu/binutils/binutils-2.45.tar.gz
wget https://ftp.gnu.org/gnu/gcc/gcc-15.2.0/gcc-15.2.0.tar.gz

tar -xf binutils-2.45.tar.gz
tar -xf gcc-15.2.0.tar.gz

# Build binutils
mkdir build-binutils && cd build-binutils
../binutils-2.45/configure --target=x86_64-elf --prefix=/usr/local --with-sysroot --disable-nls --disable-werror
make -j$(nproc) && sudo make install
cd ..

# Build GCC
mkdir build-gcc && cd build-gcc
../gcc-15.2.0/configure --target=x86_64-elf --prefix=/usr/local --disable-nls --enable-languages=c,c++ --without-headers
make all-gcc -j$(nproc) && sudo make install-gcc
make all-target-libgcc -j$(nproc) && sudo make install-target-libgcc
```

</details>

<details>
<summary><b>Linux (Arch)</b></summary>

```bash
sudo pacman -Syu

# Install basic dependencies
sudo pacman -S --needed base-devel git

# Install dependencies
sudo pacman -S make gcc g++ limine nasm
```

### Download source code `yay` from official AUR:

```bash
git clone https://aur.archlinux.org/yay.git
```

### Build and install `yay` from source code:

Navigate to the folder containing the cloned project and run the build and installation of the package:

```bash
cd yay
makepkg -si
```

### Check the installation of `yay`:

```bash
yay -V
```

## Building cross compiler for x86_64

```bash
yay -S x86_64-elf-gcc x86_64-elf-binutils
```

## Installing VirtualBox

### Package installation: Update the system and install the main package:

```bash
sudo pacman -S virtualbox
```

### Select host kernel modules

Depending on your kernel (usually `virtualbox-host-modules-arch` is used for the standard Linux kernel, or `virtualbox-host-dkms` if you are using a custom or ZEN kernel):

```bash
sudo pacman -S virtualbox-host-modules-arch
```

### Configuration after installation

Add your user to the vboxusers group to get access to USB devices:

```bash
sudo usermod -aG vboxusers $USER
```

### Load kernel modules

Load the kernel modules:

```bash
sudo modprobe vboxdrv
```

</details>

---

# Build PureC OS

clone repository

```bash
git clone https://github.com/PureC-OS/PureC-OS.git
cd PureC-OS
```

use the Python script for the build:

```bash
python purec.py
```

## Project layout

- `src/`: kernel (`src/kernel`), drivers (`src/drivers`), storage and file systems (`src/io`, `src/fs`), network stack (`src/net`), C library (`programs/PureC-OS-Core-Programs/libc`), and Ring-3 core programs (`programs/PureC-OS-Core-Programs`: `init`, `getty`, `sh`, `installer`, `netd`, `dhcpc`, `resolved`, `ntpd`, the `utils` set, and others)
- `mk/`: kernel build (`main.mk`, `toolchain.mk`, `kernel-package.mk`), code generators (syscall table, ksyms, VT font, ath9k), asset generation (`gen_assets.py`) and the package tools (`mkpkg`, `pkgsign`, `mkrepo`)
- `rootfs/`: `/etc` seed files installed by the installer
- `assets/`: install manifest (`manifest.txt`), man pages and fonts
- `PureC-OS-Test-DIST/`: the distribution: ports, desktop, packages, package registry and the Live ISO
- `docs/`: documentation, including [drivers](docs/drivers/README.md) and [syscalls](docs/syscalls-reference.md)
- `bin/`: build output (generated)

---

# TODO PureC OS Project

[todo.md](todo.md)

---

# Demo Foto

## Boot Screen

![PureC OC Boot](demo/Boot.png)

## UserSpace on the bare metal

![PureC OC UserSpace on the metal](demo/bare-metal-userspace.png)

## UserSpace

![PureC OC UserSpace](demo/userspace.png)

## System Settings

![PureC OC System Settings](demo/system-settings.png)

## Network

![PureC OC Network](demo/network.png)

## Filesystem

![PureC OC Filesystem](demo/filesystem.png)

## Hex Editor

![PureC OC Hex](demo/Hex.png)

## System Monitor

![PureC OC System Monitor](demo/system-monitor.png)
