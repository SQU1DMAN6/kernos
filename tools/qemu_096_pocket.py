#!/usr/bin/env python3
"""Replay Pocket navigation, drag copying, NVMe move and trash recovery."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import ACTIVE, PANEL, button, relative, exit_desktop
from qemu_096_terminal import contains, shown
from qemu_boot import ROOT, assert_boot, wait_for
from storage_image import FAT_START, SECTOR, prepare


def locate(vm, path):
    vm.press("ctrl-l")
    shown(vm, "Path or name:")
    vm.command(path)
    shown(vm, path)


def run(output):
    with tempfile.TemporaryDirectory(prefix="kernos-pocket-") as directory:
        _, disk = prepare(Path(directory))
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-device", "usb-mouse,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=POCKET"]
        with RecordedVM(output, ROOT / "kernos.iso", efi=True, memory="256M",
                        machine="q35,pic=off,pit=off,i8042=off", extra=devices) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("mount -rw 0")
            vm.assert_text("Mounted 0:/ read/write")
            vm.command("mkdir RAM:/Desk")
            vm.command("mkdir RAM:/Desk/Drop")
            vm.command("write RAM:/Desk/Move.txt Copied through Pocket")
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 2, PANEL)
            vm.press("ctrl-esc")
            colour(vm, 245, 35, ACTIVE)
            vm.press("down")
            vm.press("down")
            vm.press("ret")
            shown(vm, "Enter Open")
            locate(vm, "RAM:/Desk")
            for delta in (-80, -80, 0):
                relative(vm, -100, delta)
            for _ in range(2):
                button(vm, True)
                button(vm, False)
            shown(vm, "RAM:/Desk/Drop")
            vm.screenshot("double-click")
            locate(vm, "RAM:/Desk")
            wait_for(lambda: not contains(vm.screen(), "RAM:/Desk/Drop"))
            relative(vm, 0, 24)
            button(vm, True)
            colour(vm, 205, 162, ACTIVE)
            relative(vm, 0, -24)
            vm.screenshot("folder-drop-target")
            button(vm, False)
            shown(vm, "Transfer complete")
            locate(vm, "RAM:/Desk/Drop")
            relative(vm, 96, 0)
            shown(vm, "Move.txt")
            vm.press("ctrl-x")
            shown(vm, "Cut selection")
            locate(vm, "0:/")
            vm.press("ctrl-v")
            shown(vm, "Transfer complete")
            vm.press("down")
            vm.press("delete")
            shown(vm, "Moved to trash")
            vm.press("ctrl-t")
            shown(vm, "0:/.pocket-trash")
            vm.screenshot("trash")
            vm.press("ret")
            shown(vm, "Restored")
            locate(vm, "0:/")
            vm.press("down")
            vm.press("down")
            vm.press("ret")
            relative(vm, 0, 90)
            shown(vm, "Copied through Pocket")
            vm.screenshot("opened-in-qpad")
            vm.press("esc")
            exit_desktop(vm)
        actual = subprocess.check_output(
            ["mtype", "-i", f"{disk}@@{FAT_START * SECTOR}", "::/Move.txt"])
        assert actual == b"Copied through Pocket"
    for name in ("screen.ppm", "vars.fd"):
        (output / name).unlink(missing_ok=True)
    print("Pointer, drag-copy, cross-volume move, trash and QPad association passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
