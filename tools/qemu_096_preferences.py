#!/usr/bin/env python3
"""Apply live preferences using QMP, then verify FAT32 recovery after boot."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump, pixel
from qemu_094 import PANEL, button, launch, point
from qemu_096_admin import prepare_root
from qemu_096_terminal import shown
from qemu_boot import assert_boot, wait_for
from storage_image import FAT_START, SECTOR, prepare


def run(output):
    with tempfile.TemporaryDirectory(prefix="kernos-preferences-") as directory:
        work = Path(directory)
        _, disk = prepare(work / "storage")
        iso = prepare_root(work, disk, "rw")
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-device", "usb-mouse,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=PREFERENCES"]
        profile = dict(efi=True, memory="256M", machine="q35,pic=off,pit=off,i8042=off",
                       extra=devices)
        with RecordedVM(output / "configure", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("scallop")
            colour(vm, 2, 2, PANEL)
            fill = (24, 55, 69)
            wait_for(lambda: pixel(vm.screen(), 2, 540) != fill, timeout=20)
            vm.screenshot("wallpaper-before")
            launch(vm, 5)
            shown(vm, "Desktop scale")
            point(vm, (400, 300), (153, 98))
            button(vm, True)
            button(vm, False)
            shown(vm, "Wallpaper mode")
            vm.press("right")
            vm.press("a")
            colour(vm, 2, 540, fill)
            vm.screenshot("live-wallpaper-fit")
            vm.press("s")
            shown(vm, "Settings saved")
            vm.press("ctrl-alt-t")
            shown(vm, "Kernos graphical terminal")
            vm.press("alt-tab")
            shown(vm, "Wallpaper mode")
            vm.press("4")
            shown(vm, "Terminal theme")
            vm.press("down")
            vm.press("down")
            vm.press("right")
            vm.press("a")
            shown(vm, "Settings applied")
            vm.press("s")
            shown(vm, "Settings saved")
            vm.press("alt-tab")
            colour(vm, 290, 200, (34, 35, 41))
            vm.screenshot("live-terminal-theme")
            vm.press("alt-tab")
            vm.press("6")
            shown(vm, "Desktop theme")
            vm.press("right")
            vm.press("down")
            vm.press("right")
            vm.press("s")
            colour(vm, 2, 34, (38, 45, 54))
            vm.screenshot("live-desktop-appearance")
            vm.press("5")
            shown(vm, "File association")
            vm.press("ret")
            vm.type("log")
            vm.press("equal")
            vm.type("qpad")
            vm.press("ret")
            vm.press("s")
            shown(vm, "Settings saved")
            vm.press("alt-f4")
            vm.press("alt-f4")
            vm.press("ctrl-esc")
            vm.press("end")
            vm.press("ret")
            vm.assert_text("Scallop frames")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0

        fat = f"{disk}@@{FAT_START * SECTOR}"
        def read(path):
            return subprocess.check_output(["mtype", "-i", fat, f"::/config/{path}"])

        assert b"mode=fit" in read("scallop/wallpaper.conf")
        assert b"theme=slate" in read("users/default/terminal.conf")
        assert b"panel=36" in read("scallop/appearance.conf")
        assert b"log=qpad" in read("applications/associations.conf")
        corrupt = work / "corrupt.conf"
        corrupt.write_text("panel=47\ninvalid=yes\n")
        subprocess.run(["mcopy", "-o", "-i", fat, corrupt, "::/config/scallop/appearance.conf"],
                       check=True)

        with RecordedVM(output / "recovery", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("scallop")
            colour(vm, 2, 34, (38, 45, 54))
            colour(vm, 2, 540, fill)
            vm.press("ctrl-alt-t")
            colour(vm, 290, 200, (34, 35, 41))
            vm.screenshot("recovered-preferences")
    for name in ("configure", "recovery"):
        for path in ("vars.fd", "screen.ppm"):
            (output / name / path).unlink(missing_ok=True)
    print("Pointer navigation, live desktop and terminal preferences, FAT32 save and recovery passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
