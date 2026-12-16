#!/usr/bin/env python3
import argparse
import glob
import importlib.util
import os
import shutil
import sys

CORE = ["libc", "libpurecrypt", "init", "sh", "coreutils", "net-tools",
        "disk-utils", "accounts", "system"]
SKIP = {"httpget", "httpsget"}


def load_mkpackages(path):
    spec = importlib.util.spec_from_file_location("mkpackages", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def place(stage, dest):
    target = os.path.join(stage, dest)
    os.makedirs(os.path.dirname(target), exist_ok=True)
    if os.path.lexists(target):
        os.remove(target)
    return target


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--bin", required=True)
    parser.add_argument("--stage", required=True)
    args = parser.parse_args()

    core = os.path.join(args.root, "programs", "PureC-OS-Core-Programs")
    mkpackages = load_mkpackages(os.path.join(core, "mkpackages.py"))
    packages = mkpackages.load(os.path.join(core, "packages.conf"))
    programs = os.path.join(args.bin, "programs")

    shutil.rmtree(args.stage, ignore_errors=True)
    os.makedirs(args.stage)
    count = 0
    for name in CORE:
        for dest, pattern, required in mkpackages.LIBS.get(name, []):
            found = sorted(glob.glob(os.path.join(args.bin, pattern)))
            if not found and required:
                sys.exit("stage_core: missing %s for %s" % (pattern, name))
            for path in found:
                target = place(args.stage, dest + "/" + os.path.basename(path))
                if os.path.islink(path):
                    os.symlink(os.readlink(path), target)
                else:
                    shutil.copy2(path, target)
                count += 1
        for dest, source, required, mode in packages.get(name, []):
            if os.path.basename(dest) in SKIP:
                continue
            path = mkpackages.resolve(source, args.root, programs)
            if not os.path.isfile(path):
                if required:
                    sys.exit("stage_core: missing required %s for %s" % (path, name))
                print("stage_core: skip missing %s" % path)
                continue
            target = place(args.stage, dest)
            shutil.copy2(path, target)
            if mode:
                os.chmod(target, int(mode, 8))
            count += 1
    print("stage_core: %d files in %s" % (count, args.stage))


if __name__ == "__main__":
    main()
