#!/usr/bin/env python3
"""Check the supplied wallpaper, PNG modes, memory and ACPI S5 in Kernos."""

import argparse
import io
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import tarfile
import time
import zlib

from qemu_093 import RecordedVM, colour, dump
from qemu_092 import framebuffer, free_pages, pixel
from qemu_094 import ACTIVE, BG, ORANGE, PAD, PANEL, exit_desktop, launch
from qemu_boot import ROOT, assert_boot, extract_iso, find_text, staged_iso, wait_for
from storage_image import FAT_START, SECTOR, prepare


ISO = ROOT / "kernos.iso"
CASES = ("jpeg", "jpeg-high", "low-memory", "png", "power-bios", "power-efi", "no-acpi", "archive-rollback")
USB = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0"]
USB_MACHINE = "q35,pic=off,pit=off,i8042=off"


def start(vm, command="scallop"):
    vm.command(command)
    colour(vm, 2, 2, PANEL)


def ready(vm):
    assert_boot(vm)
    match = re.search(r"Boot module pages released (0x[0-9A-F]+)", vm.log())
    assert match and int(match[1], 16) > 256
    assert "[ RUNTIME ] RAM files verified" in vm.log()


def power(vm):
    vm.type("poweroff")
    vm.screenshot("poweroff-command")
    vm.press("ret")
    assert vm.process.wait(timeout=15) == 0, vm.log()
    assert "[ ACPI ] S5 types " in vm.log(), vm.log()
    assert "[ POWER ]" not in vm.log()


def clean(path):
    for item in ("screen.ppm", "vars.fd"):
        (path / item).unlink(missing_ok=True)


def jpeg(output, high):
    with RecordedVM(output, ISO, memory="4608M" if high else "256M",
                    efi=high, machine=USB_MACHINE if high else "q35",
                    extra=USB if high else ()) as vm:
        dump(output / "qemu-args.json", vm.process.args)
        ready(vm)
        vm.command("memi")
        vm.assert_text("Managed RAM bytes:")
        vm.screenshot("managed-memory")
        warm = []
        replay = {}
        for cycle in range(3):
            start(vm)
            wait_for(lambda: pixel(vm.screen(), 20, 240) != BG, timeout=35)
            vm.screenshot(f"jpeg-fill-{cycle}")
            if not cycle:
                started = time.monotonic()
                exposed_pixel = (60, 95)
                expected = pixel(vm.screen(), *exposed_pixel)
                assert expected != PAD
                launch(vm, 0)
                colour(vm, *exposed_pixel, PAD)
                launch(vm, 1)
                colour(vm, 120, 140, ORANGE)
                vm.screenshot("jpeg-with-two-clients")
                vm.press("alt-tab")
                vm.press("alt-f7")
                vm.press("right")
                vm.press("down")
                vm.press("ret")
                colour(vm, 68, 90, ACTIVE)
                vm.press("alt-f4")
                colour(vm, *exposed_pixel, expected)
                vm.press("alt-f4")
                colour(vm, *exposed_pixel, expected)
                vm.screenshot("jpeg-restored-after-close")
                replay = exit_desktop(vm, started)
            else:
                exit_desktop(vm)
            warm.append(free_pages(vm))
        assert len(set(warm)) == 1, warm
        if high:
            assert min(warm) > 1024 * 1024, warm
        _, width, height, depth, pitch = framebuffer(vm)
        dump(output / "measurements.json", {"free_pages_after_exit": warm,
             "display": [width, height, depth, pitch], "wallpaper": [4096, 4096],
             "composition": replay})
        power(vm)
    clean(output)


def png(width, height, data):
    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body)))
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(data)) + chunk(b"IEND", b""))


def copy(disk, src, name, data):
    image = f"{disk}@@{FAT_START * SECTOR}"
    src.write_bytes(data)
    subprocess.run(["mcopy", "-o", "-i", image, src, f"::/{name}"], check=True)


def mount(vm, readonly=False):
    vm.command("mount " + ("" if readonly else "-rw ") + "0")
    vm.assert_text("Mounted 0:/ read-only" if readonly else "Mounted 0:/ read/write")


def png_profile(output):
    with tempfile.TemporaryDirectory(prefix="kernos-wallpaper-") as directory:
        temp = Path(directory)
        _, disk = prepare(temp)
        fixture = temp / "asset"
        copy(disk, fixture, "test.png", png(2, 1, bytes((0, 255, 0, 0, 128, 0, 255, 0, 255))))
        copy(disk, fixture, "oversize.png", png(8192, 1, b""))
        copy(disk, fixture, "invalid.jpg", b"\xff\xd8Truncated JPEG")
        for kind in ("oversize.png", "invalid.jpg", "missing.png"):
            copy(disk, fixture, kind + ".conf", f"image=0:/{kind}\n".encode())
        copy(disk, fixture, "broken.conf", b"mode=invalid\n")
        archive = extract_iso(ISO, "/boot/runtime.tar", temp / "runtime.tar")
        wide = staged_iso(temp, ROOT / "iso/boot/kernos", lambda cfg: cfg.replace(
            "set gfxmode=auto", "set gfxmode=1024x768x32,auto"), archive)
        extra = USB + ["-drive", f"if=none,id=disk,format=raw,file={disk}",
                       "-device", "nvme,drive=disk,serial=WALLPAPER"]
        with RecordedVM(output / "configured", wide, efi=True, memory="256M",
                        machine=USB_MACHINE, extra=extra) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            ready(vm)
            mount(vm)
            w, h = vm.screen()[:2]
            assert (w, h) == (1024, 768)
            background, red, green = (16, 32, 48), (136, 16, 24), (0, 255, 0)
            for mode in ("stretch", "fill", "fit", "tile"):
                vm.command("run RAM:/scallop/wallpaper.elf --save 0:/wall.conf "
                           f"0:/test.png {mode} top-left 102030")
                vm.assert_text("Wallpaper configuration saved")
                start(vm, "scallop --config 0:/wall.conf")
                y = h - 20
                if mode == "tile":
                    colour(vm, 20, y, red)
                    colour(vm, 21, y, green)
                elif mode == "fit":
                    colour(vm, 20, y, background)
                    colour(vm, 20, 50, red)
                    colour(vm, w - 20, 50, green)
                else:
                    colour(vm, 20, y, red)
                    colour(vm, 600, y, green if mode == "stretch" else red)
                    colour(vm, w - 20, y, green)
                vm.screenshot(mode)
                exit_desktop(vm)
            for invalid in ("oversize.png.conf", "invalid.jpg.conf", "missing.png.conf", "broken.conf"):
                previous = vm.log().count("status 0x00000002")
                start(vm, "scallop --config 0:/" + invalid)
                wait_for(lambda: vm.log().count("status 0x00000002") > previous)
                colour(vm, 20, 240, BG)
                vm.screenshot("fallback-" + invalid)
                exit_desktop(vm)
            vm.command("umount 0")
            vm.assert_text("Unmounted 0:/")
            power(vm)
        clean(output / "configured")
        # Retain the actual disk across guest power cycles.
        with RecordedVM(output / "reopened", wide, efi=True, memory="256M",
                        machine=USB_MACHINE, extra=extra) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            ready(vm)
            mount(vm)
            start(vm, "scallop --config 0:/wall.conf")
            colour(vm, 20, 240, red)
            colour(vm, 21, 240, green)
            vm.screenshot("persisted-tile")
            exit_desktop(vm)
            vm.command("rm 0:/wall.conf")
            vm.command("umount 0")
            vm.assert_text("Unmounted 0:/")
            mount(vm, readonly=True)
            start(vm, "scallop --config 0:/wall.conf")
            colour(vm, 20, 240, red)
            colour(vm, 1023, 740, background)
            vm.screenshot("recovered-fit")
            exit_desktop(vm)
            vm.command("run RAM:/scallop/wallpaper.elf --save 0:/wall.conf 0:/test.png tile centre 102030")
            vm.assert_text("Wallpaper configuration save failed")
            vm.command("umount 0")
            vm.assert_text("Unmounted 0:/")
            mount(vm)
            vm.command("run RAM:/scallop/wallpaper.elf --save 0:/wall.conf 0:/test.png tile centre 102030")
            vm.assert_text("Wallpaper configuration saved")
            vm.command("cat 0:/wall.conf.recovery")
            vm.assert_text("mode=fit")
            vm.screenshot("recovery-preserved-after-save")
            start(vm, "scallop --config 0:/wall.conf")
            colour(vm, 20, 240, green)
            colour(vm, 21, 240, red)
            vm.screenshot("repaired-centred-tile")
            exit_desktop(vm)
            power(vm)
        clean(output / "reopened")


def archive_rollback(output):
    with tempfile.TemporaryDirectory(prefix="kernos-archive-") as directory:
        temp = Path(directory)
        archive = temp / "rollback.tar"
        with tarfile.open(archive, "w", format=tarfile.USTAR_FORMAT) as tar:
            for name in ("first", "duplicate", "duplicate"):
                contents = b"Page-backed runtime fixture" * 240
                entry = tarfile.TarInfo(name)
                entry.size = len(contents)
                tar.addfile(entry, io.BytesIO(contents))
        iso = staged_iso(temp, ROOT / "iso/boot/kernos", lambda cfg: cfg, archive)
        with RecordedVM(output, iso) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            assert "[ RUNTIME ] Import failed" in vm.log()
            assert "Boot module pages released" not in vm.log()
            vm.command("cat RAM:/first")
            vm.assert_text("File or directory not found")
            vm.screenshot("archive-rolled-back")
        clean(output)


def other(output, name):
    efi = name == "power-efi"
    machine = USB_MACHINE if efi else "pc,acpi=off" if name == "no-acpi" else "q35"
    with RecordedVM(output, ISO, efi=efi, machine=machine, memory="256M" if efi else "64M",
                    extra=USB if efi else ()) as vm:
        dump(output / "qemu-args.json", vm.process.args)
        ready(vm)
        if name == "low-memory":
            baseline = free_pages(vm)
            start(vm)
            wait_for(lambda: "status 0x00000002" in vm.log())
            colour(vm, 20, 240, BG)
            vm.screenshot("low-memory-fallback")
            exit_desktop(vm)
            after = free_pages(vm)
            assert after == baseline, (baseline, after)
            dump(output / "measurements.json", {"initial_pages": baseline, "after_exit": after})
        if name == "no-acpi":
            vm.command("poweroff")
            vm.assert_text("ACPI power-off unavailable: missing or invalid FADT")
            vm.command("echo Recovered")
            vm.assert_text("Recovered")
            vm.screenshot("acpi-unavailable-cli")
            assert not find_text(vm.screen(), "Unknown command or arguments:",
                                 glyph=vm.glyph())
        else:
            power(vm)
    clean(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=CASES)
    args = parser.parse_args()
    for case in args.case or CASES:
        directory = args.output.resolve() / case
        if case in ("jpeg", "jpeg-high"):
            jpeg(directory, case == "jpeg-high")
        elif case == "png":
            png_profile(directory)
        elif case == "archive-rollback":
            archive_rollback(directory)
        else:
            other(directory, case)
        print(case + " passed", flush=True)
