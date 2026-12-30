#!/usr/bin/env python3
import argparse
import hashlib
import os
import subprocess
import shutil
import sys

MANIFEST_NAME = "manifest.txt"


def cpio_newc_entry(name, data, ino=0, nlink=1, mode=0o100644):
    encoded_name = name.encode("utf-8") + b"\0"
    header = ("070701" + "%08x" % ino + "%08x" % mode +
              "%08x" % 0 + "%08x" % 0 + "%08x" % nlink + "%08x" % 0 +
              "%08x" % len(data) + "%08x" % 0 + "%08x" % 0 +
              "%08x" % 0 + "%08x" % 0 + "%08x" % len(encoded_name) +
              "%08x" % 0).encode("ascii")
    result = header + encoded_name
    result += b"\0" * ((-len(result)) % 4)
    result += data
    result += b"\0" * ((-len(result)) % 4)
    return result


def find_strip():
    for tool in (os.environ.get("STRIP"), "x86_64-elf-strip", "strip"):
        if tool and shutil.which(tool):
            return tool
    return None


def strippable(name, data):
    if data[:4] != b"\x7fELF":
        return False
    if name.startswith("/lib/modules/") or name.endswith((".o", ".a", ".ko")):
        return False
    return True


def stripped(tool, source, data, cache_dir):
    os.makedirs(cache_dir, exist_ok=True)
    key = hashlib.sha1(data).hexdigest()
    out = os.path.join(cache_dir, key)
    if not os.path.isfile(out):
        tmp = out + ".tmp"
        try:
            subprocess.run([tool, "--strip-debug", "-o", tmp, source],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            os.replace(tmp, out)
        except (OSError, subprocess.CalledProcessError):
            if os.path.exists(tmp):
                os.remove(tmp)
            return data
    with open(out, "rb") as handle:
        return handle.read()


def load_modes(path):
    modes = {}
    if not os.path.isfile(path):
        return modes
    with open(path, "r", encoding="utf-8") as handle:
        for lineno, raw in enumerate(handle, 1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            cols = line.split()
            if len(cols) != 2 or not cols[0].startswith("/"):
                raise SystemExit("modes %s:%d: want '/path octal-mode'" % (path, lineno))
            modes[cols[0]] = int(cols[1], 8) & 0o7777
    return modes


def entry_mode(name, source, data, overrides):
    if name in overrides:
        return 0o100000 | overrides[name]
    mode = os.stat(source).st_mode & 0o7777
    if data[:4] == b"\x7fELF" or data[:2] == b"#!":
        mode |= 0o111
    return 0o100000 | mode


def write_initramfs(path, files, cache_dir, overrides):
    tool = find_strip()
    contents = {}
    modes = {}
    for name, source in files.items():
        with open(source, "rb") as input_file:
            data = input_file.read()
        modes[name] = entry_mode(name, source, data, overrides)
        if tool and strippable(name, data):
            data = stripped(tool, source, data, cache_dir)
        contents[name] = data
    groups = {}
    for name, data in contents.items():
        groups.setdefault(hashlib.sha1(data).digest(), []).append(name)
    inode = {}
    links = {}
    next_ino = 1
    for names in groups.values():
        if len(names) > 1 and contents[names[0]]:
            for n in names:
                inode[n] = next_ino
                links[n] = len(names)
            next_ino += 1
    written = set()
    saved = 0
    with open(path, "wb") as handle:
        for name, data in contents.items():
            ino = inode.get(name, 0)
            if ino and ino in written:
                handle.write(cpio_newc_entry(name.lstrip("/"), b"", ino, links[name], modes[name]))
                saved += len(data)
                continue
            if ino:
                written.add(ino)
            handle.write(cpio_newc_entry(name.lstrip("/"), data, ino, links.get(name, 1), modes[name]))
        handle.write(cpio_newc_entry("TRAILER!!!", b""))
    return saved


INITRAMFS_MODULES = ("ahci", "ata", "xhci", "ehci", "ext2", "fat32")


def kernel_version(root):
    with open(os.path.join(root, "src", "kernel", "kconfig"), "r", encoding="utf-8") as handle:
        for raw in handle:
            if raw.startswith("KERNEL_VERSION="):
                return raw.split("=", 1)[1].strip()
    raise SystemExit("KERNEL_VERSION missing in src/kernel/kconfig")


def parse_manifest(path, version):
    entries = []
    seen = set()
    with open(path, "r", encoding="utf-8") as handle:
        for lineno, raw in enumerate(handle, 1):
            line = raw.strip().replace("@KVER@", version)
            if not line or line.startswith("#"):
                continue
            cols = line.split()
            if len(cols) != 5:
                raise SystemExit(
                    "manifest %s:%d: want 5 columns, got %d"
                    % (path, lineno, len(cols)))
            module, dest, alias, required, stage = cols
            if not module.startswith("/") or not dest.startswith("/"):
                raise SystemExit(
                    "manifest %s:%d: module/dest must be absolute" % (path, lineno))
            if alias != "-" and not alias.startswith("/"):
                raise SystemExit(
                    "manifest %s:%d: alias must be - or absolute" % (path, lineno))
            if required not in ("0", "1"):
                raise SystemExit(
                    "manifest %s:%d: required must be 0 or 1" % (path, lineno))
            key = (module, dest)
            if key in seen:
                raise SystemExit(
                    "manifest %s:%d: duplicate entry %s -> %s" % (path, lineno, module, dest))
            seen.add(key)
            entries.append({
                "module": module,
                "dest": dest,
                "alias": None if alias == "-" else alias,
                "required": required == "1",
                "stage": stage,
            })
    return entries


BOOT_MODULES = ("crypt", "acpi")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--iso", required=True)
    parser.add_argument("--staged", required=True)
    parser.add_argument("--modules")
    parser.add_argument("--stage")
    parser.add_argument("--module-list")
    args = parser.parse_args()

    manifest_path = os.path.join(args.root, "assets", MANIFEST_NAME)
    version = kernel_version(args.root)
    entries = parse_manifest(manifest_path, version)
    if args.module_list:
        with open(args.module_list, "r", encoding="utf-8") as handle:
            enabled = set(handle.read().split())
        module_dir = "/lib/modules/%s" % version
        entries = [entry for entry in entries
                   if os.path.dirname(entry["module"]) != module_dir
                   or os.path.splitext(os.path.basename(entry["module"]))[0] in enabled]

    os.makedirs(args.staged, exist_ok=True)
    staged_modules = {}
    initramfs_files = {}
    for entry in entries:
        module = entry["module"]
        if module in staged_modules:
            continue
        src = os.path.join(args.root, entry["stage"])
        if not os.path.isfile(src):
            if entry["required"]:
                raise SystemExit("missing REQUIRED stage file: %s" % src)
            print("gen_assets: skip missing optional %s" % module)
            continue
        dst = os.path.join(args.iso, module.lstrip("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        staged_modules[module] = True
        initramfs_files[module] = src
    with open(manifest_path, "r", encoding="utf-8") as handle:
        manifest_text = handle.read().replace("@KVER@", version)
    if args.stage:
        generated = ["", "# --- generated from the package staging root: %s ---" % args.stage]
        known = {entry["module"] for entry in entries}
        for base, dirs, names in os.walk(args.stage):
            dirs.sort()
            for name in sorted(names):
                full = os.path.join(base, name)
                module = "/" + os.path.relpath(full, args.stage).replace(os.sep, "/")
                if module in known:
                    raise SystemExit("staging file %s duplicates a manifest entry" % module)
                known.add(module)
                stage_rel = os.path.relpath(full, args.root)
                generated.append("%s %s - 1 %s" % (module, module, stage_rel))
                initramfs_files[module] = full
                dst = os.path.join(args.iso, module.lstrip("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(full, dst)
                staged_modules[module] = True
        manifest_text = manifest_text.rstrip("\n") + "\n" + "\n".join(generated) + "\n"
    modules_list = os.path.join(args.staged, "initramfs.modules")
    with open(modules_list, "w", encoding="utf-8") as handle:
        handle.write("# loaded in order from /lib/modules/%s/<name>.so before the root mount\n" % version)
        for name in INITRAMFS_MODULES:
            if "/lib/modules/%s/%s.so" % (version, name) in initramfs_files:
                handle.write(name + "\n")
    if "/etc/initramfs.modules" not in initramfs_files:
        initramfs_files["/etc/initramfs.modules"] = modules_list
        dst = os.path.join(args.iso, "etc", "initramfs.modules")
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(modules_list, dst)
        staged_modules["/etc/initramfs.modules"] = True
    staged_manifest = os.path.join(args.staged, MANIFEST_NAME)
    with open(staged_manifest, "w", encoding="utf-8") as handle:
        handle.write(manifest_text)
    iso_manifest = os.path.join(args.iso, MANIFEST_NAME)
    shutil.copyfile(staged_manifest, iso_manifest)
    staged_modules["/" + MANIFEST_NAME] = True
    initramfs_files["/" + MANIFEST_NAME] = staged_manifest

    initramfs_path = os.path.join(args.staged, "initramfs.cpio")
    overrides = load_modes(os.path.join(args.root, "assets", "modes.txt"))
    linked = write_initramfs(initramfs_path, initramfs_files,
                             os.path.join(args.staged, "strip-cache"), overrides)
    iso_initramfs = os.path.join(args.iso, "boot", "initramfs.cpio")
    os.makedirs(os.path.dirname(iso_initramfs), exist_ok=True)
    shutil.copyfile(initramfs_path, iso_initramfs)

    modules_path = os.path.join(args.staged, "limine.modules")
    with open(modules_path, "w", encoding="utf-8") as handle:
        handle.write("    module_path: boot():/boot/initramfs.cpio\n")
        handle.write("    module_path: boot():/boot/esp.img\n")
        if args.modules:
            for name in BOOT_MODULES:
                for ext in ("elf", "ko"):
                    if os.path.isfile(os.path.join(args.modules, name + "." + ext)):
                        handle.write("    module_path: boot():/lib/modules/%s.%s\n" % (name, ext))

    template_path = os.path.join(args.root, "src", "arch", "x86_64", "boot", "limine.conf.in")
    with open(template_path, "r", encoding="utf-8") as handle:
        template = handle.read()
    with open(modules_path, "r", encoding="utf-8") as handle:
        block = handle.read().rstrip("\n")
    if "@MODULES@" not in template:
        raise SystemExit("limine.conf.in has no @MODULES@ placeholder")
    final_conf = os.path.join(args.staged, "limine.conf")
    with open(final_conf, "w", encoding="utf-8") as handle:
        handle.write(template.replace("@MODULES@", block))

    print("gen_assets: %d entries, %d files in initramfs (%d KiB, %d KiB saved by hard links)"
          % (len(entries), len(initramfs_files), os.path.getsize(initramfs_path) // 1024,
             linked // 1024))


if __name__ == "__main__":
    main()
