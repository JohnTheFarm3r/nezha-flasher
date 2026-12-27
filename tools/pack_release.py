#!/usr/bin/env python3
"""Builds the release files the flasher downloads: split volumes or one ZIP, plus manifest.json.

  rom       --zip <fastboot update zip> --version 2026-12-16 --build 20261216
            a later build of the same date: --build 20261216-V2, then -V3, as in ro.lineage.version
  kernel    --images <folder> --version 2026-12-17 --build <uname -r> [--requires-rom 20261216]
  firmware  --images <folder with firmware/*.img> --global-modem <modemfirmware.img> --version OS4.0.4.0 --anti 1
"""

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import zipfile

PART_LIMIT = 1900 * 1024 * 1024  # below the 2 GiB GitHub asset limit

BOOT_STAGE = ["vbmeta", "vbmeta_system", "boot", "init_boot", "vendor_boot", "dtbo", "recovery", "pvmfw", "vendor_kernel_boot"]
VBMETA_SYSTEM = ["system", "system_ext", "product"]  # BOARD_AVB_VBMETA_SYSTEM
KERNEL_SET = ["boot", "vendor_boot", "system_dlkm", "vendor_dlkm"]  # the kernel and all of its modules
LOGICAL = ["system", "system_ext", "product", "vendor", "odm", "system_dlkm", "vendor_dlkm", "odm_dlkm"]
ROM_PARTITIONS = ["vbmeta_system", "init_boot", "recovery", "system", "system_ext", "product", "vendor", "odm"]
FIRMWARE = {
    "abl": 335872, "xbl": 1186784, "xbl_config": 393256, "multiimgqti": 12088, "multiimgoem": 32768,
    "tme_seq_patch": 4864, "tme_fw": 207936, "tme_config": 43760, "xbl_ac_config": 44388, "uefi": 2793272,
    "aop": 421652, "aop_config": 28568, "tz": 4229516, "hyp": 1531512, "modem": 167772160,
    "modemfirmware": 176959488, "bluetooth": 8388608, "dsp": 77594624, "keymaster": 3363272, "spuservice": 90568,
    "devcfg": 57192, "qupfw": 64720, "uefisecapp": 201160, "imagefv": 6299648, "shrm": 183072, "cpucp": 454284,
    "idmanager": 65992, "featenabler": 105440, "xbl_ramdump": 896920, "cpucp_dtb": 12088, "soccp": 8388608,
    "soccp_debug": 72480, "soccp_dcd": 20328, "pdp": 376696, "pdp_cdb": 12088, "tz_ac_config": 64868,
    "hyp_ac_config": 77156, "dcp": 8388608, "tz_qti_config": 138596, "secretkeeper": 1053128,
    "vm-bootsys": 33018052, "qtvm_dtbo": 5242880, "pvmfw": 1048576, "countrycode": 1048576,
}
GLOBAL_MODEM_SIZE = 177156096
# A ROM build: its date, and -V2, -V3 ... for a later build of the same date. The flasher compares both.
ROM_BUILD = re.compile(r"\d{8}(-V([2-9]|[1-9]\d+))?")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(8 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def describe(path):
    return {"name": os.path.basename(path), "size": os.path.getsize(path), "sha256": sha256(path)}


def split(path, out_dir):
    """Raw byte split into name.001, name.002, ... when larger than the limit."""
    size = os.path.getsize(path)
    if size <= PART_LIMIT:
        return [path]
    parts = []
    with open(path, "rb") as f:
        index = 1
        while True:
            data_left = PART_LIMIT
            part = os.path.join(out_dir, "%s.%03d" % (os.path.basename(path), index))
            with open(part, "wb") as o:
                while data_left:
                    chunk = f.read(min(data_left, 8 << 20))
                    if not chunk:
                        break
                    o.write(chunk)
                    data_left -= len(chunk)
            if os.path.getsize(part) == 0:
                os.remove(part)
                break
            parts.append(part)
            index += 1
    return parts


def verification_disabled(vbmeta):
    """True when the vbmeta turns off hashtree and verification, so its hashes do not have to match the ROM."""
    with open(vbmeta, "rb") as f:
        header = f.read(256)
    return header[:4] == b"AVB0" and struct.unpack(">I", header[120:124])[0] & 3 == 3


def make_zip(path, files):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, allowZip64=True, compresslevel=6) as z:
        for src, name in files:
            z.write(src, name)


def check_fastboot_info(zip_path):
    with zipfile.ZipFile(zip_path) as z:
        info = z.read("fastboot-info.txt").decode()
        android = z.read("android-info.txt").decode()
    if "require board=nezha" not in android:
        sys.exit("android-info.txt does not require board=nezha")
    allowed = set(BOOT_STAGE + LOGICAL)
    for raw in info.splitlines():
        w = raw.split()
        if not w or w[0].startswith("#"):
            continue
        ok = (w[0] == "version" and len(w) == 2) or w == ["update-super"] or w == ["reboot", "fastboot"] \
            or (w[:2] == ["if-wipe", "erase"] and len(w) == 3 and w[2] in ("userdata", "metadata")) \
            or (w[0] == "flash" and w[-1] in allowed and all(x == "--apply-vbmeta" for x in w[1:-1]))
        if not ok:
            sys.exit("fastboot-info.txt line not accepted by the flasher: " + raw)


def build_in_name(zip_path):
    """The ROM build a package name like lineage-24.0-20261216-UNOFFICIAL-V2-nezha-update.zip says, or None."""
    words = os.path.basename(zip_path).split("-")
    dates = [i for i, w in enumerate(words) if re.fullmatch(r"\d{8}", w)]
    if not dates:
        return None
    later = [w for w in words[dates[0] + 1:] if re.fullmatch(r"[Vv]\d+", w)]
    v = int(later[0][1:]) if later else 1
    return words[dates[0]] + ("-V%d" % v if v > 1 else "")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("type", choices=["rom", "kernel", "firmware"])
    p.add_argument("--zip")
    p.add_argument("--images")
    p.add_argument("--global-modem")
    p.add_argument("--version", required=True)
    p.add_argument("--build", default="")
    p.add_argument("--requires-rom", default="")
    p.add_argument("--anti", type=int, default=-1)
    p.add_argument("--out", required=True)
    a = p.parse_args()
    if a.type == "rom" and not ROM_BUILD.fullmatch(a.build):
        sys.exit("--build must be the build in ro.lineage.version: YYYYMMDD, or YYYYMMDD-V2, -V3 ... for a later build of that date")
    if a.requires_rom and not ROM_BUILD.fullmatch(a.requires_rom):
        sys.exit("--requires-rom must be a ROM build: YYYYMMDD, or YYYYMMDD-V2, -V3 ...")
    os.makedirs(a.out, exist_ok=True)
    manifest = {"type": a.type, "device": "nezha", "version": a.version, "build": a.build}

    if a.type == "rom":
        if not a.zip:
            sys.exit("--zip is required")
        named = build_in_name(a.zip)
        if named and named != a.build:
            sys.exit("--build %s does not match the package name, which says %s" % (a.build, named))
        check_fastboot_info(a.zip)
        manifest["package"] = describe(a.zip)
        parts = split(a.zip, a.out)
        manifest["parts"] = [describe(x) for x in parts]
    else:
        files, images = [], []
        if a.type == "kernel":
            for part in BOOT_STAGE + LOGICAL:
                src = os.path.join(a.images, part + ".img")
                if os.path.exists(src):
                    files.append((src, part + ".img"))
                    images.append({"file": part + ".img", "partition": part})
            names = [p for _, p in files]
            names = [n[:-4] for n in names]
            # AVB: every changed image needs the vbmeta that carries its hash, from the same build.
            if any(n not in ("vbmeta", "vbmeta_system") for n in names) and "vbmeta" not in names:
                sys.exit("vbmeta.img from the same build is required")
            if any(n in VBMETA_SYSTEM for n in names) and "vbmeta_system" not in names:
                sys.exit("vbmeta_system.img from the same build is required")
            # A complete kernel runs on any ROM build. Without --requires-rom, refuse what may not boot.
            if a.requires_rom:
                manifest["requires_rom"] = a.requires_rom
            else:
                missing = [n for n in KERNEL_SET if n not in names]
                if missing:
                    sys.exit("add " + ", ".join(missing) + " from the same build, or --requires-rom: "
                             "the kernel and its modules must come from one build")
                if any(n in names for n in ROM_PARTITIONS):
                    sys.exit("--requires-rom is required: the package replaces parts of the ROM")
                if not verification_disabled(os.path.join(a.images, "vbmeta.img")):
                    sys.exit("--requires-rom is required: vbmeta has verification on and matches only its own ROM build")
        else:
            if a.anti < 0 or not a.global_modem:
                sys.exit("--anti and --global-modem are required")
            for part, size in FIRMWARE.items():
                src = os.path.join(a.images, "firmware", part + ".img")
                if os.path.getsize(src) != size:
                    sys.exit("unexpected size: " + src)
                files.append((src, part + ".img"))
                entry = {"file": part + ".img", "partition": part}
                if part == "modemfirmware":
                    entry["variant"] = "cn"
                images.append(entry)
            if os.path.getsize(a.global_modem) != GLOBAL_MODEM_SIZE:
                sys.exit("unexpected size: " + a.global_modem)
            files.append((a.global_modem, "modemfirmware-global.img"))
            images.append({"file": "modemfirmware-global.img", "partition": "modemfirmware", "variant": "global"})
            manifest["anti"] = a.anti
        if not files:
            sys.exit("no images found")
        for (src, _), entry in zip(files, images):
            entry["size"] = os.path.getsize(src)
            entry["sha256"] = sha256(src)
        zip_path = os.path.join(a.out, "nezha-%s-%s.zip" % (a.type, a.version))
        make_zip(zip_path, files)
        parts = split(zip_path, a.out)
        if parts != [zip_path]:
            os.remove(zip_path)
        manifest["images"] = images
        manifest["parts"] = [describe(x) for x in parts]

    with open(os.path.join(a.out, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2)
    print("Upload these files to the release:")
    for x in manifest["parts"]:
        print("  " + x["name"])
    print("  manifest.json")


if __name__ == "__main__":
    main()
