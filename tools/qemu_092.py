#!/usr/bin/env python3
"""Exercise graphics surfaces and CLI recovery using QEMU keyboard input."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from qemu_boot import ROOT, VM, assert_boot, extract_iso, find_text, staged_iso, wait_for


PROBE = "run RAM:/apps/tests/graphics_probe.elf "
HIGH_ADDRESS = 0x1001FEE03
PADDING = 37
GUARD = 11
SENTINEL = 0xA5
BASE = (16, 28, 44)
RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)
CYAN = (0, 255, 255)
YELLOW = (255, 255, 0)
SCENE = {
    (2, 2): YELLOW, (8, 2): BASE, (21, 30): RED, (137, 30): GREEN,
    (253, 30): BLUE, (35, 83): RED, (160, 83): GREEN,
    (35, 170): BLUE, (160, 170): YELLOW, (230, 84): BLUE,
    (280, 114): (128, 0, 127), (65, 205): RED, (219, 213): GREEN,
    (1, 230): GREEN, (1, 233): YELLOW, (0, 236): BLUE, (1, 236): YELLOW,
    (199, 150): BASE, (205, 150): BASE,
}


def logs(vm, name, **data):
    (vm.output / name).write_text(json.dumps(data, indent=2) + "\n")


def framebuffer(vm):
    match = re.search(
        r"Framebuffer (0x[\dA-F]+) size (0x[\dA-F]+)x(0x[\dA-F]+) "
        r"bpp (0x[\dA-F]+) pitch (0x[\dA-F]+)", vm.log())
    assert match, vm.log()
    return tuple(int(value, 16) for value in match.groups())


def pixel(screen, x, y):
    width, height, data = screen
    assert 0 <= x < width and 0 <= y < height, (width, height, x, y)
    index = (y * width + x) * 3
    return tuple(data[index:index + 3])


def validate_pixels(screen, expected, depth):
    # Allow rounding differences when expanding quantised colour channels.
    tolerance = 5 if depth <= 16 else 0
    results = {}
    for (x, y), wanted in expected.items():
        actual = pixel(screen, x, y)
        assert max(abs(a - b) for a, b in zip(actual, wanted)) <= tolerance, (
            (x, y), actual, wanted)
        results[f"{x},{y}"] = {"expected": wanted, "actual": actual}
    return results


def start(vm, mode, acquisitions=1):
    vm.command(PROBE + mode)
    wait_for(lambda: vm.log().count("[ SURFACE ] Display acquired") == acquisitions)


def free_pages(vm):
    vm.command("clear")
    vm.command("memi -frames")
    vm.assert_text("Free physical pages:", row=1)
    raster = vm.screen()
    digits = ""
    for col in range(len("Free physical pages: "), 40):
        digit = next((digit for digit in "0123456789"
                      if find_text(raster, digit, col=col, row=1, glyph=vm.glyph())), None)
        if digit is None:
            break
        digits += digit
    return int(digits)


def caret(vm):
    width, height = vm.glyph()
    prompt = "RAM:/ => "
    screen = vm.screen()
    row = next(row for row in range(screen[1] // height)
               if find_text(screen, prompt, row=row, glyph=(width, height)))
    x, y = len(prompt) * width + width // 2, (row + 1) * height - 1
    previous = pixel(screen, x, y)
    transitions = []
    start = time.monotonic()
    while len(transitions) < 6 and time.monotonic() - start < 5:
        value = pixel(vm.screen(), x, y)
        if value != previous:
            transitions.append(time.monotonic())
            previous = value
            if len(transitions) == 1:
                vm.screenshot("caret-on" if value[0] else "caret-off")
            if len(transitions) == 2:
                vm.screenshot("caret-on" if value[0] else "caret-off")
        time.sleep(0.012)
    intervals = [round((b - a) * 1000, 2)
                 for a, b in zip(transitions, transitions[1:])]
    cycles = [round((b - a) * 1000, 2)
              for a, b in zip(transitions, transitions[2:])]
    logs(vm, "caret.json", transition_intervals_ms=intervals, cycles_ms=cycles)
    assert len(intervals) == 5 and all(420 <= value <= 580 for value in intervals), intervals
    assert all(900 <= value <= 1100 for value in cycles), cycles


def process_seconds(vm):
    stats = Path(f"/proc/{vm.process.pid}/stat").read_text().rsplit(") ", 1)[1].split()
    return (int(stats[11]) + int(stats[12])) / os.sysconf("SC_CLK_TCK")


def native(vm, depth, with_caret=False, lifecycle=False):
    assert_boot(vm)
    physical, width, height, actual_depth, pitch = framebuffer(vm)
    assert actual_depth == depth, vm.log()
    assert vm.screen()[:2] == (width, height)
    if with_caret:
        caret(vm)

    memory = {}
    if lifecycle:
        memory["before"] = free_pages(vm)
        vm.command("clear")

    start(vm, "demo")
    initial = validate_pixels(vm.screen(), SCENE, depth)
    vm.screenshot("scene")
    if with_caret:
        stable = vm.screen()
        time.sleep(0.55)
        assert vm.screen() == stable, "CLI changed the graphics display"

    vm.press("spc")
    updated = dict(SCENE)
    updated.update({(0, 0): CYAN, (21, 30): CYAN, (199, 150): YELLOW,
                    (width - 1, height - 1): GREEN})
    wait_for(lambda: pixel(vm.screen(), 21, 30) == CYAN)
    updates = validate_pixels(vm.screen(), updated, depth)
    vm.screenshot("partial")

    mark = time.monotonic()
    cpu_start = process_seconds(vm)
    vm.press("b", pause=0)
    wait_for(lambda: pixel(vm.screen(), 300, 200) == CYAN)
    elapsed = time.monotonic() - mark
    cpu_seconds = process_seconds(vm) - cpu_start
    assert pixel(vm.screen(), 160, 84) == BLUE
    vm.screenshot("benchmark")
    logs(vm, "measurements.json", dimensions=(width, height), pitch=pitch,
         depth=depth, framebuffer=hex(physical),
         surface_bytes_rounded=2 * ((width * height * 4 + 4095) // 4096) * 4096,
         benchmark={"rectangles": 300, "rectangle_size": (160, 100),
                    "keyboard_to_marker_seconds": round(elapsed, 6),
                    "presentations_per_second": round(300 / elapsed, 2),
                    "qemu_process_cpu_seconds": round(cpu_seconds, 3),
                    "qemu_cpu_percent_one_core": round(100 * cpu_seconds / elapsed, 2)},
         samples={"initial": initial, "partial": updates})

    vm.press("esc")
    vm.assert_text("Graphics surface checks passed")
    vm.assert_text("Process exited with status 0")
    vm.assert_text("RAM:/ =>")
    vm.screenshot("cli-restored")
    assert vm.log().count("Display released") == 1
    if lifecycle:
        memory["after_explicit_release"] = free_pages(vm)
        for count, (mode, exception) in enumerate(
                (("implicit", None), ("fault", 6), ("nx", 14), ("revoke", 14)), 2):
            vm.command("clear")
            start(vm, mode, count)
            vm.press("esc")
            if exception:
                vm.assert_text(f"Process terminated by exception {exception}")
            else:
                vm.assert_text("Process exited with status 0")
            vm.assert_text("RAM:/ =>")
            vm.screenshot("cli-after-" + mode)
            assert vm.log().count("Display released") == count
            memory["after_" + mode] = free_pages(vm)
        logs(vm, "reclamation.json", free_physical_pages=memory)
        assert len(set(memory.values())) == 1, memory
        log = vm.log()
        faults = re.findall(
            r"\[ USER FAULT \] PID .*? vector (0x[\dA-F]+)"
            r" error (0x[\dA-F]+) RIP (0x[\dA-F]+)(?: CR2 (0x[\dA-F]+))?", log)
        assert [int(entry[0], 16) for entry in faults] == [6, 14, 14], faults
        assert int(faults[1][1], 16) & 0x15 == 0x15, faults
        assert int(faults[2][1], 16) & 0x15 == 0x04, faults
        assert int(faults[1][3], 16) == int(faults[2][3], 16), faults

    vm.command("clear")
    vm.command("kcalc 5-2")
    vm.assert_text("3", row=1)
    vm.assert_text("Process exited with status 0", row=2)
    vm.screenshot("cli-application")
    assert "[ FATAL ]" not in vm.log() and "[ FAULT ]" not in vm.log()


def high_framebuffer(vm, depth):
    wait_for(lambda: "Shell prompt drawn" in vm.log())
    physical, width, height, actual_depth, pitch = framebuffer(vm)
    stride = (depth + 7) // 8
    assert (physical, width, height, actual_depth, pitch) == (
        HIGH_ADDRESS, 640, 480, depth, 640 * stride + PADDING)
    dump = vm.output / "physical-buffer.bin"

    def physical_bytes():
        vm.call("pmemsave", val=physical - GUARD, size=pitch * height + GUARD * 2,
                filename=str(dump))
        raw = dump.read_bytes()
        guard = bytes([SENTINEL]) * GUARD
        assert raw[:GUARD] == raw[-GUARD:] == guard
        pad = bytes([SENTINEL]) * PADDING
        assert all(raw[GUARD + y * pitch + width * stride:
                       GUARD + (y + 1) * pitch] == pad for y in range(height))
        return raw[GUARD:-GUARD]

    def reconstruct(raw):
        pixels = bytearray(width * height * 3)
        for y in range(height):
            first = y * pitch
            data = raw[first:first + width * stride]
            if depth == 32:
                assert not any(data[3::4]), "The reserved display byte was written"
                for channel in range(3):
                    start = y * width * 3 + channel
                    pixels[start:start + width * 3:3] = data[channel::4]
            else:
                for x in range(width):
                    packed = data[x * 2] | data[x * 2 + 1] << 8
                    assert packed < 0x8000, "The reserved display bit was written"
                    for channel, shift in enumerate((10, 5, 0)):
                        pixels[(y * width + x) * 3 + channel] = (
                            ((packed >> shift) & 31) * 255 + 15) // 31
        return width, height, pixels

    def save(name, screen):
        w, h, pixels = screen
        subprocess.run(["magick", "ppm:-", str(vm.output / (name + ".png"))],
                       input=f"P6\n{w} {h}\n255\n".encode() + pixels, check=True)

    boot = reconstruct(physical_bytes())
    assert find_text(boot, "RAM:/ =>")
    save("physical-boot", boot)

    start(vm, "demo")
    scene = reconstruct(physical_bytes())
    initial = validate_pixels(scene, SCENE, depth)
    save("physical-scene", scene)

    vm.press("spc")
    updated = dict(SCENE)
    updated.update({(0, 0): CYAN, (21, 30): CYAN, (199, 150): YELLOW,
                    (width - 1, height - 1): GREEN})
    partial = wait_for(lambda: (screen if pixel(screen := reconstruct(physical_bytes()),
                                               21, 30) == CYAN else None))
    updates = validate_pixels(partial, updated, depth)
    save("physical-partial", partial)

    vm.press("esc")
    restored = wait_for(lambda: (screen if find_text(screen := reconstruct(physical_bytes()),
                                                   "Graphics surface checks passed") else None))
    assert find_text(restored, "Process exited with status 0")
    save("physical-cli-restored", restored)
    assert "Display released" in vm.log()
    assert "[ FATAL ]" not in vm.log() and "[ FAULT ]" not in vm.log()
    logs(vm, "measurements.json", dimensions=(width, height), pitch=pitch, depth=depth,
         framebuffer=hex(physical), unchanged_padding_per_row=PADDING,
         unchanged_guard_bytes_each_end=GUARD, guard_and_padding_sentinel=hex(SENTINEL),
         samples={"initial": initial, "partial": updates})


def run(case, output):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kernos092-") as tempdir:
        temp = Path(tempdir)
        details = {
            "bios-rgb24": (24, False, None, False),
            "bios-pit-only": (24, False, None, False),
            "bios-rgb565": (16, False, "800x600x16", False),
            "ovmf-rgb32": (32, True, "1024x768x32", False),
            "high-rgb555": (15, True, "640x480x32", True),
            "high-swapped-rgb32": (32, True, "640x480x32", True),
        }
        depth, efi, requested_mode, high = details[case]
        iso = ROOT / "kernos.iso"
        options = dict(efi=efi)
        if case == "bios-pit-only":
            options["machine"] = "pc,acpi=off"
        if requested_mode:
            archive = extract_iso(iso, "/boot/runtime.tar", temp / "runtime.tar")
            kernel = ROOT / (f"build/test-graphics-framebuffer-{depth}"
                             if high else "iso/boot/kernos")
            iso = staged_iso(temp, kernel, lambda config: config.replace(
                "gfxmode=auto", f"gfxmode={requested_mode},auto"), runtime=archive)
            (output / "iso.log").write_bytes((temp / "iso.log").read_bytes())
        if efi:
            options.update(machine="q35,pic=off,pit=off,i8042=off", memory="256M",
                           extra=["-device", "qemu-xhci,id=inputs",
                                  "-device", "usb-kbd,bus=inputs.0"])
        if high:
            guard = temp / "framebuffer-sentinel.bin"
            guard.write_bytes(bytes([SENTINEL]) * (
                (640 * ((depth + 7) // 8) + PADDING) * 480 + 2 * GUARD))
            options.update(machine="q35,max-ram-below-4g=256M,pic=off,pit=off,i8042=off",
                           memory="512M", video="ramfb",
                           extra=options["extra"] + [
                               "-device", f"loader,file={guard},addr={HIGH_ADDRESS - GUARD:#x},"
                                          "force-raw=on"])
        with VM(output, iso, **options) as vm:
            logs(vm, "qemu-args.json", args=vm.process.args)
            if efi:
                wait_for(lambda: "boot keyboard ready" in vm.log())
            if high:
                high_framebuffer(vm, depth)
            else:
                native(vm, depth, with_caret=case in (
                    "bios-rgb24", "ovmf-rgb32", "bios-pit-only"),
                    lifecycle=case == "bios-rgb24")
                if case == "bios-pit-only":
                    assert " from PIT" in vm.log(), vm.log()
        for scratch in ("screen.ppm", "physical-buffer.bin", "vars.fd"):
            (output / scratch).unlink(missing_ok=True)
    print(f"{case} passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    cases = ("bios-rgb24", "bios-rgb565", "ovmf-rgb32", "high-rgb555",
             "high-swapped-rgb32", "bios-pit-only")
    parser.add_argument("--case", choices=cases, action="append")
    args = parser.parse_args()
    for case in args.case or cases:
        run(case, args.output / case)
