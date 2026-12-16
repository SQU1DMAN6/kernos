#!/usr/bin/env python3
"""Verify Pocket tree moves and interrupted trash handling through QMP."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import PANEL, exit_desktop, launch
from qemu_096_pocket import locate
from qemu_096_terminal import shown
from qemu_boot import ROOT, assert_boot
from storage_image import FAT_START, SECTOR, prepare


def run(output):
    with tempfile.TemporaryDirectory(prefix="kernos-pocket-tree-") as directory:
        work = Path(directory)
        _, disk = prepare(work / "storage")
        fat = f"{disk}@@{FAT_START * SECTOR}"
        subprocess.run(["mmd", "-i", fat, "::/.pocket-trash",
                        "::/.pocket-trash/Item000000AA"], check=True)
        origin = work / "origin"
        origin.write_text("uncommitted\nBundle")
        subprocess.run(["mcopy", "-i", fat, origin,
                        "::/.pocket-trash/Item000000AA/origin"], check=True)
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=POCKETTREE"]
        with RecordedVM(output, ROOT / "kernos.iso", efi=True, memory="256M",
                        machine="q35,pic=off,pit=off,i8042=off", extra=devices) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("mount -rw 0")
            vm.assert_text("Mounted 0:/ read/write")
            for cmd in ("mkdir RAM:/Stage", "mkdir RAM:/Stage/Bundle",
                        "mkdir RAM:/Stage/Bundle/Nested",
                        "write RAM:/Stage/Bundle/Root.txt Bundle root",
                        "write RAM:/Stage/Bundle/Nested/Leaf.txt Verified child bytes"):
                vm.command(cmd)
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 2, PANEL)
            launch(vm, 2)
            shown(vm, "Enter Open")
            locate(vm, "RAM:/Stage")
            shown(vm, "Bundle")
            vm.press("ctrl-x")
            shown(vm, "Cut selection")
            locate(vm, "0:/")
            vm.press("ctrl-v", pause=0.3)
            shown(vm, "Transfer complete")
            vm.screenshot("tree-moved")
            vm.press("down")
            vm.press("delete")
            shown(vm, "Moved to trash")
            vm.press("ctrl-n")
            shown(vm, "Path or name:")
            vm.command("Bundle")
            vm.press("ctrl-t")
            shown(vm, "0:/.pocket-trash")
            vm.press("ret")
            shown(vm, "Original name in use")
            vm.screenshot("restore-collision")
            vm.command("Recovered")
            shown(vm, "Restored with new name")
            locate(vm, "0:/Recovered/Nested")
            shown(vm, "Leaf.txt")
            vm.screenshot("restored-tree")
            locate(vm, "0:/")
            vm.press("down")
            vm.press("delete")
            shown(vm, "Moved to trash")
            vm.press("ctrl-t")
            vm.press("ctrl-e")
            shown(vm, "Type yes:")
            vm.command("no")
            shown(vm, "Deletion cancelled")
            vm.press("ctrl-e")
            vm.command("yes")
            shown(vm, "Trash emptied")
            vm.screenshot("empty-trash")
            vm.press("esc")
            exit_desktop(vm)
            vm.command("stat RAM:/Stage/Bundle")
            vm.assert_text("File or directory not found")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0
        for name, expected in (("Root.txt", b"Bundle root"),
                               ("Nested/Leaf.txt", b"Verified child bytes")):
            actual = subprocess.check_output(["mtype", "-i", fat, f"::/Recovered/{name}"])
            assert actual == expected
        trash = subprocess.check_output(["mdir", "-b", "-i", fat, "::/.pocket-trash"])
        assert not trash, trash
    for artifact in ("vars.fd", "screen.ppm"):
        (output / artifact).unlink(missing_ok=True)
    print("Verified recursive move, collision recovery and confirmed tree removal passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
