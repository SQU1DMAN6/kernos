#!/usr/bin/env python3
"""Exercise process snapshots and live, persistent display settings."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import BG, PANEL, launch
from qemu_096_terminal import shown
from qemu_boot import ROOT, assert_boot, extract_iso, staged_iso
from storage_image import prepare


def run(output):
    with tempfile.TemporaryDirectory(prefix="kernos-system-") as directory:
        work = Path(directory)
        _, disk = prepare(work / "storage")
        guid = subprocess.check_output(["sfdisk", "--part-uuid", disk, "1"], text=True).strip()
        release = ROOT / "kernos.iso"
        archive = extract_iso(release, "/boot/runtime.tar", work / "runtime.tar")
        kernel = extract_iso(release, "/boot/kernos", work / "kernos")
        iso = staged_iso(work, kernel, lambda cfg: cfg.replace(
            "kernos runtime", f"kernos runtime root=PARTUUID={guid} rootmode=rw", 1), archive)
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=SETTINGS"]
        machine = "q35,pic=off,pit=off,i8042=off"
        with RecordedVM(output / "configure", iso, efi=True, memory="256M",
                        machine=machine, extra=devices) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("run RAM:/apps/tests/invalid_access.elf")
            vm.assert_text("Process terminated by exception")
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 29, PANEL)
            launch(vm, 3)
            shown(vm, "Parent   State")
            shown(vm, "scallop.elf")
            vm.screenshot("process-snapshot")
            vm.press("2")
            shown(vm, "Managed physical pages")
            vm.screenshot("resource-snapshot")
            vm.press("3")
            shown(vm, "FAT32")
            vm.screenshot("storage-snapshot")
            vm.press("4")
            shown(vm, "Fault")
            vm.screenshot("fault-snapshot")
            vm.press("esc")
            launch(vm, 5)
            shown(vm, "Desktop scale")
            vm.press("right")
            vm.press("a")
            colour(vm, 2, 36, PANEL)
            colour(vm, 2, 39, BG)
            vm.screenshot("live-scale")
            vm.press("s", pause=0.25)
            vm.screenshot("persistent-scale")
            vm.press("esc")
            vm.press("ctrl-esc")
            vm.press("end")
            vm.press("ret")
            vm.assert_text("Scallop frames")
            vm.command("cat X:/config/system/display.conf")
            vm.assert_text("scale=125")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0
        with RecordedVM(output / "reboot", iso, efi=True, memory="256M",
                        machine=machine, extra=devices) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 36, PANEL)
            colour(vm, 2, 39, BG)
            vm.screenshot("scale-after-reboot")
    for name in ("configure", "reboot"):
        for artifact in ("screen.ppm", "vars.fd"):
            (output / name / artifact).unlink(missing_ok=True)
    print("System inspector and live display settings passed across reboot")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
