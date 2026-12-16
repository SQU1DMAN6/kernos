#!/usr/bin/env python3
"""Drive independently attached Scallop terminal tabs and a legacy editor."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import ACTIVE, PANEL, exit_desktop
from qemu_boot import FONTS, ROOT, assert_boot, wait_for
from storage_image import FAT_START, SECTOR, prepare


INK = bytes((233, 241, 239))


def contains(screen, phrase):
    width, height, pixels = screen
    font = FONTS[8, 16]
    rows = [[offset * 8 + column for offset, char in enumerate(phrase)
             for column in range(8) if font[ord(char) * 16 + row] & (128 >> column)]
            for row in range(16)]
    sample = max(range(16), key=lambda row: len(rows[row]))
    first = rows[sample][0]
    for y in range(16, height):
        line = pixels[y * width * 3:(y + 1) * width * 3]
        at = line.find(INK)
        while at >= 0:
            x = at // 3 - first
            top = y - sample
            if at % 3 == 0 and 0 <= x <= width - len(phrase) * 8 and top + 15 < height:
                if all(line[(x + c) * 3:(x + c) * 3 + 3] == INK for c in rows[sample]):
                    if all(pixels[((top + r) * width + x + c) * 3:
                                  ((top + r) * width + x + c) * 3 + 3] == INK
                           for r, cells in enumerate(rows) for c in cells):
                        return True
            at = line.find(INK, at + 3)
    return False


def shown(vm, phrase):
    try:
        wait_for(lambda: contains(vm.screen(), phrase), timeout=10)
    except AssertionError:
        vm.screenshot("terminal-assertion")
        raise AssertionError(phrase)


def replay(output, disk):
    options = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
               "-drive", f"if=none,id=disk,format=raw,file={disk}",
               "-device", "nvme,drive=disk,serial=TERMINAL"]
    with RecordedVM(output, ROOT / "kernos.iso", efi=True, memory="256M",
                    machine="q35,pic=off,pit=off,i8042=off", extra=options) as vm:
        dump(output / "qemu-args.json", vm.process.args)
        assert_boot(vm)
        vm.command("mount -rw 0")
        vm.assert_text("Mounted 0:/ read/write")
        vm.command("write 0:/tab.path /KTest")
        vm.command("scallop --no-wallpaper")
        colour(vm, 2, 2, PANEL)
        vm.press("ctrl-alt-t")
        shown(vm, "Kernos graphical terminal")
        vm.command("cd RAM:/apps")
        shown(vm, "RAM:/apps => ")
        vm.command("run hello")
        shown(vm, "Hello from the Kernos userspace")
        vm.command("setpath 0:/tab.path")
        vm.command("echo $PATH")
        shown(vm, "0:/tab.path")
        shown(vm, "0:/KTest")
        vm.command("echo First tab")
        shown(vm, "First tab")
        vm.press("ctrl-shift-t")
        shown(vm, "RAM:/ => ")
        vm.command("echo Second tab")
        shown(vm, "Second tab")
        assert not contains(vm.screen(), "First tab")
        vm.command("echo $PATH")
        shown(vm, "9:/system/bin")
        vm.press("pgup")
        shown(vm, "RAM:/.path.env")
        assert not contains(vm.screen(), "0:/tab.path")
        vm.screenshot("second-tab")
        vm.press("pgdn")
        vm.press("ctrl-tab")
        shown(vm, "RAM:/apps => ")
        shown(vm, "First tab")
        vm.press("up")
        vm.screenshot("first-tab-history")
        vm.press("ctrl-tab")
        vm.command("run RAM:/apps/tests/invalid_access.elf")
        shown(vm, "Child faulted")
        vm.command("kvim RAM:/TermTest.txt")
        shown(vm, "NORMAL")
        vm.type("iSaved from qtterminal")
        vm.press("esc")
        vm.command(":wq")
        shown(vm, "RAM:/ => ")
        vm.command("cat RAM:/TermTest.txt")
        shown(vm, "Saved from qtterminal")
        vm.screenshot("saved-through-kvim")
        vm.command("kvim 0:/Terminal.txt")
        shown(vm, "NORMAL")
        vm.press("alt-f8")
        vm.press("right")
        vm.press("down")
        vm.press("ret")
        colour(vm, 700, 75, ACTIVE)
        shown(vm, "NORMAL")
        vm.press("i")
        shown(vm, "INSERT")
        vm.type("NVMe save after resize", pause=0.065)
        vm.press("esc")
        vm.command(":wq")
        shown(vm, "RAM:/ => ")
        vm.type("echo Shared clipboard")
        vm.press("shift-home")
        vm.press("ctrl-shift-c")
        vm.press("backspace")
        vm.press("ctrl-alt-t")
        wait_for(lambda: vm.log().count("[ ELF ] Starting RAM:/system/bin/qtterminal.elf") == 2)
        colour(vm, 76, 95, ACTIVE)
        vm.press("ctrl-shift-v")
        shown(vm, "Shared clipboard")
        vm.press("ret")
        vm.screenshot("two-terminal-windows")
        vm.press("alt-f4")
        shown(vm, "Saved from qtterminal")
        vm.press("ctrl-shift-w")
        shown(vm, "RAM:/apps => ")
        exit_desktop(vm)
        vm.command("cat RAM:/TermTest.txt")
        vm.assert_text("Saved from qtterminal")
        vm.screenshot("shell-restored")
    for item in ("screen.ppm", "vars.fd"):
        (output / item).unlink(missing_ok=True)
    print("terminal sessions passed", flush=True)


def run(output):
    with tempfile.TemporaryDirectory(prefix="kernos-terminal-") as directory:
        _, disk = prepare(Path(directory))
        fat = f"{disk}@@{FAT_START * SECTOR}"
        subprocess.run(["mmd", "-i", fat, "::/KTest"], check=True)
        replay(output, disk)
        assert subprocess.check_output(
            ["mtype", "-i", f"{disk}@@{FAT_START * SECTOR}", "::/Terminal.txt"]
        ) == b"NVMe save after resize"
        print("NVMe editor save verified", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
