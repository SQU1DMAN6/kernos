#!/usr/bin/env python3
"""Drive native root alias changes and check credential protection."""

import argparse
from pathlib import Path
import secrets
import string
import subprocess
import tempfile

from qemu_093 import dump
from qemu_096_admin import AdminVM, verifier
from qemu_boot import ROOT, assert_boot
from storage_image import FAT_SECTORS, FAT_START, SECTOR, prepare


def check(vm, command, expected):
    vm.command("clear")
    vm.command(command)
    vm.assert_text(expected)


def run(output, iso):
    password = "".join(secrets.choice(string.ascii_lowercase) for _ in range(8))
    with tempfile.TemporaryDirectory(prefix="kernos-runtime-root-") as directory:
        work = Path(directory)
        _, first = prepare(work / "first")
        _, second = prepare(work / "second")
        _, many = prepare(work / "many")
        table = "label: gpt\nunit: sectors\n"
        table += "".join(
            f"start={409600 + i * 8},size=8,type=0fc63daf-8483-4772-8e79-3d69d8477de4\n"
            for i in range(88))
        table += (f"start={FAT_START},size={FAT_SECTORS},"
                  "type=ebd0a0a2-b9e5-4433-87c0-68b6b72699c7\n")
        subprocess.run(["sfdisk", "--quiet", "--wipe", "never", "--wipe-partitions",
                        "never", many], input=table, text=True, check=True)
        marker = work / "Root.txt"
        for disk, label in ((first, "First root marker"), (second, "Second root marker"),
                            (many, "Partition 92 marker")):
            marker.write_text(label + "\n")
            subprocess.run(["mcopy", "-i", f"{disk}@@{FAT_START * SECTOR}",
                            marker, "::/Root.txt"], check=True)
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0"]
        for index, disk in enumerate((first, second, many)):
            devices += ["-drive", f"if=none,id=disk{index},format=raw,file={disk}",
                        "-device", f"nvme,drive=disk{index},serial=ROOT{index}"]
        profile = dict(efi=True, memory="256M",
                       machine="q35,pic=off,pit=off,i8042=off", extra=devices)
        with AdminVM(output / "switch", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            check(vm, "cat X:/Root.txt", "Invalid or unmounted path")
            check(vm, "mount alias 0", "X:/ now refers to 0:/")
            check(vm, "cat X:/Root.txt", "First root marker")
            check(vm, "write X:/New.txt blocked", "Read-only")
            check(vm, "mount alias 128", "Invalid partition number")
            check(vm, "cat X:/Root.txt", "First root marker")
            check(vm, "mount alias 1", "Unsupported")
            check(vm, "cat X:/Root.txt", "First root marker")
            check(vm, "mount alias 92", "X:/ now refers to 92:/")
            check(vm, "cat X:/Root.txt", "Partition 92 marker")
            vm.screenshot("partition-92-selected")
            check(vm, "mount alias 0", "X:/ now refers to 0:/")

            check(vm, "mount -rw 2", "Mounted 2:/ read/write")
            vm.command("mkdir 2:/import")
            vm.command("mkdir 2:/import/system")
            vm.command("mkdir 2:/import/system/admin")
            check(vm, "mv 2:/import 2:/config", "Access denied")
            vm.command("mkdir 2:/config")
            vm.command("mkdir 2:/config/system")
            check(vm, "mkdir 2:/config/system/admin", "Access denied")
            check(vm, "cd X:/", "0:/ => ")
            check(vm, "mount alias 2", "X:/ now refers to 2:/")
            check(vm, "cat Root.txt", "First root marker")
            check(vm, "cat X:/Root.txt", "Second root marker")
            check(vm, "mount alias 2", "X:/ now refers to 2:/")
            vm.screenshot("root-switched-with-cwd-preserved")

            vm.command("admin setup")
            vm.prompt("minimum-length-prompt")
            vm.secret(password[:-1])
            vm.assert_text("Value out of range")
            vm.command("admin setup")
            vm.prompt("eight-character-provision")
            vm.secret(password)
            vm.secret(password)
            vm.assert_text("Administrator password configured")

            check(vm, "mount alias 0", "X:/ now refers to 0:/")
            check(vm, "cat 2:/config/system/admin/VERIFY.BIN", "Access denied")
            check(vm, "rm -r 2:/config", "Access denied")
            vm.command("cd RAM:/")
            check(vm, "umount 0", "Unmounted 0:/")
            check(vm, "cat X:/Root.txt", "Invalid or unmounted path")
            check(vm, "mount alias 2", "X:/ now refers to 2:/")
            check(vm, "admin setup", "Already exists")
            vm.screenshot("verifier-preserved-after-switch")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0
        verifier(second, password)

        with AdminVM(output / "reboot", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            check(vm, "cat X:/Root.txt", "Invalid or unmounted path")
            check(vm, "mount alias 2", "X:/ now refers to 2:/")
            check(vm, "cat X:/Root.txt", "Second root marker")
            vm.screenshot("reboot-root-selected-read-only")
    for name in ("switch", "reboot"):
        for path in ("vars.fd", "screen.ppm"):
            (output / name / path).unlink(missing_ok=True)
    print("Runtime root selection, mount modes, rebind, password length and protected storage passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--iso", type=Path, default=ROOT / "kernos.iso")
    args = parser.parse_args()
    run(args.output, args.iso.resolve())
