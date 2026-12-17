#!/usr/bin/env python3
"""Check prompt flow, keyboard scrolling and foreground child recovery."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump, pixel
from qemu_094 import PANEL, exit_desktop
from qemu_096_terminal import contains, shown
from qemu_boot import FONTS, ROOT, assert_boot, wait_for
from storage_image import FAT_START, SECTOR, prepare


def line_at(vm, row, text):
    font = FONTS[8, 16]
    ink = (233, 241, 239)
    x, y = 48, 113 + 16 * row

    def matches():
        screen = vm.screen()
        return all(
            pixel(screen, x + 8 * n + col, y + r) == ink
            for n, char in enumerate(text)
            for r in range(16)
            for col in range(8)
            if font[ord(char) * 16 + r] & (128 >> col))

    try:
        wait_for(matches, timeout=8)
    except AssertionError:
        vm.screenshot("unexpected-transcript-row")
        raise AssertionError(f"Expected {text!r} on transcript row {row}")


def run(output, iso):
    with tempfile.TemporaryDirectory(prefix="kernos-transcript-") as directory:
        work = Path(directory)
        _, disk = prepare(work)
        lines = work / "Transcript.txt"
        lines.write_text("".join(f"Transcript row {i:02d}\n" for i in range(45)))
        subprocess.run(["mcopy", "-i", f"{disk}@@{FAT_START * SECTOR}",
                        lines, "::/Transcript.txt"], check=True)
        options = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-device", "usb-mouse,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=TRANSCRIPT"]
        with RecordedVM(output, iso, efi=True, memory="256M",
                        machine="q35,pic=off,pit=off,i8042=off", extra=options) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("mount 0")
            vm.assert_text("Mounted 0:/ read-only")
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 2, PANEL)
            vm.press("ctrl-alt-t")
            line_at(vm, 0, "Kernos graphical terminal")
            line_at(vm, 1, "RAM:/ => ")
            vm.command("echo First output")
            line_at(vm, 2, "First output")
            line_at(vm, 3, "RAM:/ => ")
            vm.command("echo Second output")
            line_at(vm, 4, "Second output")
            line_at(vm, 5, "RAM:/ => ")
            vm.screenshot("prompt-follows-output")

            vm.type("echo " + "A" * 66 + "Wrapped input")
            shown(vm, "Wrapped input")
            vm.screenshot("wrapped-draft")
            vm.press("ret")
            shown(vm, "Wrapped input")
            vm.command("clear")
            line_at(vm, 0, "RAM:/ => ")
            vm.command("cat 0:/Transcript.txt")
            shown(vm, "Transcript row 44")
            assert not contains(vm.screen(), "Transcript row 00")
            vm.press("ctrl-shift-up")
            shown(vm, "Transcript row 00")
            assert not contains(vm.screen(), "Transcript row 44")
            vm.screenshot("one-page-up")
            vm.press("shift-down")
            shown(vm, "Transcript row 21")
            vm.press("esc")
            shown(vm, "Transcript row 44")
            vm.screenshot("followed-latest-output")

            vm.command("repeat")
            shown(vm, "Type anything")
            vm.command("Foreground child")
            shown(vm, "Foreground child")
            vm.press("ctrl-shift-t")
            vm.command("echo Independent tab")
            shown(vm, "Independent tab")
            assert not contains(vm.screen(), "Foreground child")
            vm.press("ctrl-tab")
            shown(vm, "Foreground child")
            vm.press("ctrl-c")
            shown(vm, "Child interrupted")
            vm.command("echo Shell regained control")
            shown(vm, "Shell regained control")
            vm.screenshot("child-reaped")
            exit_desktop(vm)
    for path in ("vars.fd", "screen.ppm"):
        (output / path).unlink(missing_ok=True)
    print("In-flow prompt, wrapping, scrollback, tab isolation and foreground reaping passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--iso", type=Path, default=ROOT / "kernos.iso")
    args = parser.parse_args()
    run(args.output, args.iso.resolve())
