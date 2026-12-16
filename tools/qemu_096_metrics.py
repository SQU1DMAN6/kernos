#!/usr/bin/env python3
"""Measure desktop resource use and verify reaping across restarts."""

import argparse
from pathlib import Path
import time

from qemu_092 import framebuffer, free_pages, pixel
from qemu_093 import RecordedVM, colour, dump
from qemu_094 import PANEL, cpu_sample, exit_desktop, launch, relative
from qemu_096_terminal import shown
from qemu_boot import FONTS, ROOT, assert_boot


def count_from_panel(screen, x, y):
    font = FONTS[8, 16]
    ink = (233, 241, 239)
    digits = []
    for position in range(10):
        grid = [sum(128 >> col for col in range(8)
                    if pixel(screen, x + 8 * position + col, y + row) == ink)
                for row in range(16)]
        number = next((digit for digit in "0123456789"
                       if list(font[ord(digit) * 16:(ord(digit) + 1) * 16]) == grid),
                      None)
        if number is None:
            break
        digits.append(number)
    assert digits, (x, y)
    return int("".join(digits))


def run(output):
    options = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
               "-device", "usb-mouse,bus=input.0"]
    with RecordedVM(output, ROOT / "kernos.iso", efi=True, memory="256M",
                    machine="q35,pic=off,pit=off,i8042=off", extra=options) as vm:
        dump(output / "qemu-args.json", vm.process.args)
        assert_boot(vm)
        initial = free_pages(vm)
        cpu, completed = {}, []
        for cycle in range(3):
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 2, PANEL)
            started = time.monotonic()
            if cycle == 0:
                cpu["idle_desktop"] = cpu_sample(vm, 1)
                launch(vm, 3)
                shown(vm, "Executable")
                vm.press("2")
                shown(vm, "Free physical pages")
                # First window content origin is (48, 89). Resource value
                # x is 240 in that content, with rows in 20-pixel steps.
                before = vm.screen()
                desktop = count_from_panel(before, 288, 165)
                surface = count_from_panel(before, 288, 285)
                vm.screenshot("desktop-resources")
                vm.press("ctrl-alt-t")
                shown(vm, "Kernos graphical terminal")
                cpu["desktop_with_terminal_and_inspector"] = cpu_sample(vm, 1)
                vm.press("alt-tab")
                shown(vm, "Free physical pages")
                after = vm.screen()
                terminal = count_from_panel(after, 288, 165)
                vm.screenshot("terminal-resources")
                for i in range(12):
                    relative(vm, 3 if i % 2 else -3, 8)
                vm.press("alt-f4")
                vm.press("alt-f4")
            else:
                vm.press("ctrl-alt-t")
                shown(vm, "Kernos graphical terminal")
                vm.command("echo restart")
                shown(vm, "restart")
                vm.press("alt-f4")
            if cycle == 0:
                presentation = exit_desktop(vm, started)
            else:
                exit_desktop(vm)
            completed.append(free_pages(vm))
        assert completed == [initial] * 3, (initial, completed)
        assert terminal < desktop < initial
        dump(output / "measurements.json", {
            "framebuffer_address_width_height_bpp_pitch": framebuffer(vm),
            "host_cpu_percent_of_one_core": cpu,
            "free_physical_pages": {
                "cli_initial": initial, "desktop_and_inspector": desktop,
                "desktop_inspector_and_terminal": terminal,
                "after_each_exit": completed,
            },
            "surface_pages_desktop_and_inspector": surface,
            "compositor_counters": presentation,
        })
    for artifact in ("vars.fd", "screen.ppm"):
        (output / artifact).unlink(missing_ok=True)
    print("Composition, active and idle resources and three complete reaps verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
