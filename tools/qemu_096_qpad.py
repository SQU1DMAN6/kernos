#!/usr/bin/env python3
"""Edit text and a large FAT32 binary through QPad's real keyboard path."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import ACTIVE, PANEL, exit_desktop
from qemu_096_terminal import shown
from qemu_boot import ROOT, assert_boot
from storage_image import FAT_START, SECTOR, prepare


def run(output):
    with tempfile.TemporaryDirectory(prefix="kernos-qpad-") as directory:
        temp = Path(directory)
        _, disk = prepare(temp)
        fixture = temp / "Bytes.bin"
        initial = bytes(range(256)) * 5120
        fixture.write_bytes(initial)
        fat = f"{disk}@@{FAT_START * SECTOR}"
        subprocess.run(["mcopy", "-i", fat, fixture, "::/Bytes.bin"], check=True)
        text = temp / "Paragraph.txt"
        paragraph = b"Long text with wrapping and paging. " * 110
        text.write_bytes(paragraph)
        subprocess.run(["mcopy", "-i", fat, text, "::/Paragraph.txt"], check=True)
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=QPAD"]
        with RecordedVM(output, ROOT / "kernos.iso", efi=True, memory="256M",
                        machine="q35,pic=off,pit=off,i8042=off", extra=devices) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("mount -rw 0")
            vm.assert_text("Mounted 0:/ read/write")
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 2, PANEL)
            vm.press("ctrl-esc")
            colour(vm, 245, 35, ACTIVE)
            vm.press("down")
            vm.press("down")
            vm.press("down")
            vm.press("down")
            vm.press("ret")
            shown(vm, "Untitled")
            vm.type("Text edited in QPad")
            vm.press("ctrl-z")
            vm.press("ctrl-y")
            vm.press("shift-home")
            vm.press("ctrl-shift-c")
            vm.press("ctrl-alt-t")
            shown(vm, "Kernos graphical terminal")
            vm.press("ctrl-shift-v")
            shown(vm, "RAM:/ => Text edited in QPad")
            vm.screenshot("clipboard-with-terminal")
            vm.press("alt-f4")
            shown(vm, "Untitled")
            vm.press("ctrl-s")
            shown(vm, "Save As")
            vm.command("RAM:/Draft.txt")
            shown(vm, "Saved")
            vm.screenshot("text")
            vm.press("ctrl-o")
            shown(vm, "Open")
            vm.command("0:/Bytes.bin")
            shown(vm, "00 01 02")
            vm.press("insert")
            vm.type("ab")
            shown(vm, "AB 01 02")
            vm.screenshot("hex")
            vm.press("f4")
            shown(vm, "10101011")
            vm.press("1")
            shown(vm, "10000001")
            vm.screenshot("binary")
            vm.press("ctrl-s")
            shown(vm, "Saved")
            vm.press("ctrl-o")
            vm.command("0:/Paragraph.txt")
            shown(vm, "Long text with wrapping")
            vm.screenshot("wrapped-text")
            vm.press("ctrl-shift-end")
            vm.press("ctrl-shift-c")
            vm.press("ctrl-n")
            for _ in range(18):
                vm.press("ctrl-shift-v", pause=0.12)
            vm.press("ctrl-s")
            shown(vm, "Save As")
            vm.command("0:/Spilled.txt")
            shown(vm, "Saved")
            vm.screenshot("spilled-document")
            vm.press("esc")
            exit_desktop(vm)
            vm.command("cat RAM:/Draft.txt")
            vm.assert_text("Text edited in QPad")
            vm.screenshot("saved-text-in-cli")
        actual = subprocess.check_output(["mtype", "-i", fat, "::/Bytes.bin"])
        assert actual == bytes((0xAB, 0x81)) + initial[2:]
        spilled = subprocess.check_output(["mtype", "-i", fat, "::/Spilled.txt"])
        assert len(spilled) > 64 * 1024
        assert spilled == paragraph * 18
        print(f"Verified {len(spilled)} edited bytes across temporary blocks")
    for temporary in ("vars.fd", "screen.ppm"):
        (output / temporary).unlink(missing_ok=True)
    print("Text, hex, binary and 1.25 MiB preserved-byte save passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    run(parser.parse_args().output)
