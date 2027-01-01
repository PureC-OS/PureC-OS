#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 pablaofficeal, PureC OS
"""Попробовать свежее ядро, не трогая рабочее. Запускать в PureC OS от root.

Ядро и свой initramfs ложатся рядом с рабочими, в конец меню Limine
добавляется пункт "New kernel". По умолчанию грузится всё то же старое ядро.
Одного пункта в меню мало: модули ядро ищет в initramfs по своей версии, и со
старым initramfs новое ядро не увидит диск.
"""
import argparse
import os
import shutil
import subprocess
import sys

TITLE = "/New kernel"
# Короткие имена: загрузочный раздел это FAT, длинные там выходят боком.
KERNEL = "knew.elf"
INITRAMFS = "initnew.cpi"
CONFIGS = ("limine.conf", "EFI/BOOT/limine.conf", "boot/limine/limine.conf")
MKINITCPIO = ("/sbin/mkinitcpio", "/usr/sbin/mkinitcpio")


def kernel_version(tree):
    with open(os.path.join(tree, "src/kernel/kconfig"), encoding="utf-8") as f:
        for line in f:
            if line.startswith("KERNEL_VERSION="):
                return line.split("=", 1)[1].strip()
    sys.exit("KERNEL_VERSION is missing in src/kernel/kconfig")


def install(source, target):
    """Скопировать и перечитать: битое ядро лучше заметить сейчас."""
    shutil.copyfile(source, target)
    with open(source, "rb") as a, open(target, "rb") as b:
        if a.read() != b.read():
            sys.exit(f"{target}: written data does not match")
    print(f"{target}: {os.path.getsize(target)} bytes")


def drop_entry(lines):
    """Убрать наш пункт от прошлого раза, чужие не трогать."""
    kept, skipping = [], False
    for line in lines:
        if line.startswith("/"):
            skipping = line.split(" (")[0].strip() == TITLE
        if not skipping:
            kept.append(line)
    while kept and not kept[-1].strip():
        kept.pop()
    return kept


def add_entry(path, version):
    with open(path, encoding="utf-8") as f:
        lines = drop_entry(f.read().splitlines())
    cmdline = next((l for l in lines if l.strip().startswith("cmdline:")), None)
    resolution = next((l for l in lines if l.strip().startswith("resolution:")), None)
    if not cmdline or "root=" not in cmdline:
        sys.exit(f"{path}: no cmdline with root=, nothing to copy")
    lines += ["", f"{TITLE} ({version})", cmdline, "    protocol: limine"]
    if resolution:
        lines.append(resolution)
    lines += [f"    kernel_path: boot():/boot/{KERNEL}",
              "    module_path: boot():/EFI/BOOT/BOOTX64.EFI",
              f"    module_path: boot():/boot/{INITRAMFS}"]
    text = "\n".join(lines) + "\n"
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    with open(path, encoding="utf-8") as f:
        if f.read() != text:
            sys.exit(f"{path}: written data does not match")
    print(f"{path}: entry added")


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--tree", default=os.path.join(here, "../.."))
    p.add_argument("--sysroot", default="/")
    p.add_argument("--mkinitcpio")
    args = p.parse_args()

    tree = os.path.abspath(args.tree)
    version = kernel_version(tree)
    boot = os.path.join(args.sysroot, "boot")
    configs = [c for c in (os.path.join(boot, n) for n in CONFIGS) if os.path.isfile(c)]
    if not configs:
        sys.exit(f"{boot}: no limine.conf, is the boot partition mounted?")
    tool = args.mkinitcpio or next((t for t in MKINITCPIO if os.path.exists(t)), None)
    if not tool:
        sys.exit("mkinitcpio not found")

    modules = os.path.join(args.sysroot, "lib/modules", version)
    os.makedirs(modules, exist_ok=True)
    built = os.path.join(tree, "bin/modules")
    for name in sorted(os.listdir(built)):
        install(os.path.join(built, name), os.path.join(modules, name))

    work = os.path.join(tree, "bin/try")
    os.makedirs(os.path.join(work, "boot"), exist_ok=True)
    kernel = os.path.join(work, KERNEL)
    subprocess.run(["strip", "--strip-debug", "-o", kernel,
                    os.path.join(tree, "bin/kernel/kernel-limine.elf")], check=True)
    subprocess.run([tool, "-b", work, "-g", "-k", version], check=True)

    # Меню правим последним: сорвалось раньше, и пункта на пустоту не будет.
    install(kernel, os.path.join(boot, "boot", KERNEL))
    install(os.path.join(work, "boot/initramfs.cpio"), os.path.join(boot, "boot", INITRAMFS))
    for path in configs:
        add_entry(path, version)
    os.sync()
    print(f"done: reboot and pick 'New kernel ({version})'")


if __name__ == "__main__":
    main()
