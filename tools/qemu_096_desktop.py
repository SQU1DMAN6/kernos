#!/usr/bin/env python3
"""Check scaled Scallop chrome, pointer hit testing and font selection."""

import argparse
from pathlib import Path
import tempfile

from qemu_092 import framebuffer
from qemu_093 import RecordedVM, colour, dump
from qemu_094 import ACTIVE, BG, PAD, PANEL, button, exit_desktop, relative
from qemu_boot import ROOT, assert_boot, extract_iso, staged_iso


def replay(vm, scale, font, *, pointer):
    factor = scale * (2 if font == "kernos16x32" else 1)

    def px(value):
        return (value * factor + 50) // 100

    vm.command(f"scallop --no-wallpaper --scale {scale} --font {font}")
    colour(vm, 2, px(30) - 1, PANEL)
    colour(vm, 2, px(30) + 1, BG)
    if pointer:
        width, height = vm.screen()[:2]
        for _ in range(max(width, height) // 200 + 2):
            relative(vm, -100, -100)
        relative(vm, 12, 12)
        button(vm, True)
        button(vm, False)
    else:
        vm.press("ctrl-esc")
    colour(vm, px(244), px(34), ACTIVE)
    vm.screenshot(f"launcher-{font}-{scale}")
    vm.press("ret")
    colour(vm, px(60), px(95), PAD)
    vm.press("alt-f7")
    vm.press("right")
    vm.press("down")
    vm.press("ret")
    colour(vm, px(68), px(90), ACTIVE)
    vm.screenshot(f"moved-{font}-{scale}")
    vm.press("alt-f4")
    colour(vm, px(68), px(90), BG)
    vm.press("ctrl-esc")
    vm.press("end")
    vm.press("ret")
    vm.assert_text("Scallop frames ")
    vm.assert_text("Process exited with status 0")


def run(output):
    image = ROOT / "kernos.iso"
    devices = ["-device", "qemu-xhci,id=inputs", "-device", "usb-kbd,bus=inputs.0",
               "-device", "usb-mouse,bus=inputs.0"]
    machine = "q35,pic=off,pit=off,i8042=off"
    with RecordedVM(output / "scales", image, efi=True, memory="256M",
                    machine=machine, extra=devices) as vm:
        dump(vm.output / "qemu-args.json", vm.process.args)
        assert_boot(vm)
        dump(vm.output / "display.json", framebuffer(vm))
        for scale in (100, 125, 150, 175, 200):
            replay(vm, scale, "kernos8x16", pointer=True)
            print(f"{scale}% passed", flush=True)
        vm.command("scallop --no-wallpaper --scale 200 --font kernos16x32")
        colour(vm, 2, 29, PANEL)
        colour(vm, 2, 31, BG)
        vm.screenshot("large-scale-fallback")
        exit_desktop(vm)
    with tempfile.TemporaryDirectory(prefix="kernos-096-display-") as directory:
        temp = Path(directory)
        runtime = extract_iso(image, "/boot/runtime.tar", temp / "runtime.tar")
        kernel = extract_iso(image, "/boot/kernos", temp / "kernos")
        wide = staged_iso(temp, kernel, lambda cfg: cfg.replace(
            "set gfxmode=auto", "set gfxmode=1920x1080x32,1024x768x32,auto"),
            runtime)
        with RecordedVM(output / "large-font", wide, efi=True, memory="512M",
                        machine=machine, extra=devices) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            _, width, height, *_ = framebuffer(vm)
            assert width >= 1024 and height >= 768
            dump(vm.output / "display.json", framebuffer(vm))
            replay(vm, 125, "kernos16x32", pointer=False)
            print("Kernos16x32 at 125% passed", flush=True)
    for case in ("scales", "large-font"):
        for artifact in ("screen.ppm", "vars.fd"):
            (output / case / artifact).unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    run(parser.parse_args().output)
