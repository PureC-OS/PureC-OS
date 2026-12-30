#!/usr/bin/env python3
import argparse
import os
import sys

from kconfiglib import BOOL, TRISTATE, Kconfig


def report(kconf):
    for sym in kconf.unique_defined_syms:
        wanted = sym.user_value
        if wanted is None:
            continue
        if sym.orig_type in (BOOL, TRISTATE):
            wanted = ("n", "m", "y")[wanted]
        if wanted != sym.str_value:
            print("kconfig: CONFIG_%s=%s is not possible, using %s"
                  % (sym.name, wanted, sym.str_value), file=sys.stderr)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=("sync", "menuconfig", "defconfig", "olddefconfig"))
    parser.add_argument("--root", required=True)
    parser.add_argument("--config", required=True)
    parser.add_argument("--out")
    args = parser.parse_args()

    os.environ["srctree"] = args.root
    os.environ["KCONFIG_CONFIG"] = args.config
    kconf = Kconfig(os.path.join(args.root, "Kconfig"))
    kconf.warn_assign_undef = True

    if args.command == "menuconfig":
        from menuconfig import menuconfig
        menuconfig(kconf)
        return
    if args.command == "defconfig":
        print(kconf.write_config(args.config))
        return
    if os.path.isfile(args.config):
        kconf.load_config(args.config)
        report(kconf)
    if args.command == "olddefconfig":
        print(kconf.write_config(args.config))
        return
    if not args.out:
        parser.error("sync needs --out")
    os.makedirs(args.out, exist_ok=True)
    kconf.write_config(os.path.join(args.out, "auto.conf"), save_old=False)
    kconf.write_autoconf(os.path.join(args.out, "autoconf.h"))


if __name__ == "__main__":
    main()
