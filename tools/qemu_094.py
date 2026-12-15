#!/usr/bin/env python3
"""Drive Scallop and the installer-port USB handover through QMP."""
import argparse
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from qemu_boot import ROOT, assert_boot, find_text, wait_for
from qemu_092 import framebuffer, free_pages, pixel, process_seconds
from qemu_093 import RecordedVM, colour, dump
from storage_image import FAT_START, SECTOR, prepare

BG = (24, 55, 69)
PANEL = (32, 41, 50)
ACTIVE = (0, 110, 119)
PAD = (48, 52, 75)
ORANGE = (206, 118, 79)
GREEN = (77, 170, 144)
FIXTURE = "RAM:/apps/tests/scallop-fixture.elf"


def open_desktop(vm, fixture=False):
    vm.command("scallop --no-wallpaper" + (" " + FIXTURE if fixture else ""))
    colour(vm, 2, 2, PANEL)
    colour(vm, 20, 240, BG)


def launch(vm, index):
    vm.press("ctrl-esc")
    colour(vm, 245, 35, ACTIVE)
    for _ in range(index):
        vm.press("down")
    vm.press("ret")


def exit_desktop(vm, started=None):
    vm.press("ctrl-esc")
    colour(vm, 245, 35, ACTIVE)
    vm.press("end")
    vm.press("ret")
    vm.assert_text("Scallop frames")
    vm.assert_text("Process exited with status 0")
    vm.screenshot("cli-restored")
    screen, glyph = vm.screen(), vm.glyph()
    row = next(y for y in range(screen[1] // glyph[1])
               if find_text(screen, "Scallop frames ", row=y, glyph=glyph))
    col = 0
    metrics = {}
    for prefix, key in (("Scallop frames ", "frames"), (", pixels ", "pixels"),
                        (", composition TSC cycles ", "composition_cycles")):
        assert find_text(screen, prefix, col=col, row=row, glyph=glyph)
        col += len(prefix)
        digits = []
        while col < screen[0] // glyph[0]:
            digit = next((digit for digit in "0123456789"
                          if find_text(screen, digit, col=col, row=row, glyph=glyph)), None)
            if digit is None:
                break
            digits.append(digit)
            col += 1
        assert digits, prefix
        metrics[key] = int("".join(digits))
    calibration = re.search(r"TSC cycles/ms (0x[0-9A-F]+)", vm.log())
    if calibration:
        metrics["composition_ms"] = round(metrics["composition_cycles"] /
                                           int(calibration[1], 16), 3)
    if started:
        metrics["presentations_per_second_during_replay"] = round(
            metrics["frames"] / (time.monotonic() - started), 2)
    return metrics


def cpu_sample(vm, seconds):
    start = time.monotonic()
    initial = process_seconds(vm)
    time.sleep(seconds)
    return round((process_seconds(vm) - initial) / (time.monotonic() - start) * 100, 1)


def keyboard(vm):
    memory = {"before": free_pages(vm)}
    open_desktop(vm, fixture=True)
    started = time.monotonic()
    idle = cpu_sample(vm, 0.5)
    vm.press("ctrl-alt-t")
    colour(vm, 60, 95, PAD)
    vm.screenshot("terminal-shortcut-fixture")
    vm.press("r")
    colour(vm, 60, 95, (72, 81, 111))
    colour(vm, 355, 96, BG)
    vm.press("f")
    colour(vm, 60, 95, BG)
    wait_for(lambda: "[ USER FAULT ]" in vm.log())
    vm.screenshot("client-fault")
    launch(vm, 0)
    colour(vm, 60, 95, PAD)
    one = cpu_sample(vm, 0.5)
    launch(vm, 1)
    colour(vm, 120, 140, ORANGE)
    two = cpu_sample(vm, 0.5)
    colour(vm, 110, 138, (152, 154, 165))
    vm.screenshot("two-clients")
    vm.press("spc")
    colour(vm, 120, 140, GREEN)
    vm.press("alt-tab")
    colour(vm, 120, 140, PAD)
    vm.press("alt-f7")
    vm.press("right")
    vm.press("down")
    vm.press("ret")
    colour(vm, 68, 90, ACTIVE)
    vm.press("alt-f8")
    vm.press("right")
    vm.press("down")
    vm.press("ret")
    colour(vm, 354, 91, ACTIVE)
    vm.screenshot("keyboard-move-resize")
    vm.press("alt-f9")
    colour(vm, 68, 90, BG)
    vm.press("ctrl-esc")
    vm.press("right")
    vm.press("ret")
    colour(vm, 354, 91, ACTIVE)
    vm.screenshot("keyboard-restored-window")
    vm.press("alt-f4")
    colour(vm, 354, 91, BG)
    vm.press("alt-f4")
    colour(vm, 120, 140, BG)
    metrics = exit_desktop(vm, started)
    memory["after_first"] = free_pages(vm)
    open_desktop(vm)
    launch(vm, 0)
    colour(vm, 60, 95, PAD)
    vm.press("ctrl-alt-t")
    # The release ISO has no terminal in the normal PATH.
    vm.screenshot("terminal-unavailable")
    exit_desktop(vm)
    memory["after_restart"] = free_pages(vm)
    assert len(set(memory.values())) == 1, memory
    return {"free_physical_pages": memory, "composition": metrics,
            "host_cpu_percent_one_core": {
        "idle": idle, "one_static_client": one, "two_static_clients": two}}


def relative(vm, x, y):
    vm.call("input-send-event", events=[
        {"type": "rel", "data": {"axis": "x", "value": x}},
        {"type": "rel", "data": {"axis": "y", "value": y}},
    ])
    time.sleep(0.045)


def button(vm, down):
    vm.call("input-send-event", events=[
        {"type": "btn", "data": {"button": "left", "down": down}}
    ])
    time.sleep(0.055)


def point(vm, start, end):
    x, y = start
    while (x, y) != end:
        dx = max(-40, min(40, end[0] - x))
        dy = max(-40, min(40, end[1] - y))
        relative(vm, dx, dy)
        x, y = x + dx, y + dy


def attach(vm, index, bus):
    vm.call("device_add", driver="usb-mouse", bus=bus, port="1",
            id=f"pointer{index}")
    wait_for(lambda: vm.log().count("boot pointer ready") == index)


def detach(vm, index):
    vm.call("device_del", id=f"pointer{index}")
    wait_for(lambda: vm.log().count("pointer disconnected") == index)


def mouse(vm, usb):
    width, height = vm.screen()[:2]
    open_desktop(vm)
    if usb:
        tree = vm.monitor("info qtree")
        (vm.output / "usb-topology.txt").write_text(tree)
        prefix = tree.split('dev: usb-storage, id "install"')[0]
        bus = re.findall(r"bus: ([^\s]+)", prefix)[-1]
        vm.call("device_del", id="install")
        time.sleep(0.35)
        attach(vm, 1, bus)
    point(vm, (width // 2, height // 2), (36, 15))
    button(vm, True)
    button(vm, False)
    colour(vm, 245, 35, ACTIVE)
    vm.screenshot("pointer-launcher")
    point(vm, (36, 15), (80, 42))
    button(vm, True)
    button(vm, False)
    colour(vm, 60, 95, PAD)
    # The click starts in client content. Release outside must still reach it.
    point(vm, (80, 42), (140, 125))
    button(vm, True)
    colour(vm, 80, 115, GREEN)
    point(vm, (140, 125), (370, 260))
    button(vm, False)
    colour(vm, 80, 115, (115, 146, 203))
    point(vm, (370, 260), (130, 76))
    button(vm, True)
    relative(vm, 38, 32)
    button(vm, False)
    colour(vm, 125, 104, ACTIVE)
    vm.screenshot("pointer-drag")
    point(vm, (168, 108), (360, 253))
    button(vm, True)
    relative(vm, 25, 20)
    button(vm, False)
    colour(vm, 384, 110, ACTIVE)
    vm.screenshot("pointer-resize")
    if usb:
        point(vm, (385, 273), (150, 155))
        button(vm, True)
        colour(vm, 115, 145, GREEN)
        detach(vm, 1)
        colour(vm, 115, 145, (115, 146, 203))
        attach(vm, 2, bus)
        button(vm, False)
        relative(vm, 9, 8)
        button(vm, True)
        colour(vm, 115, 145, GREEN)
        button(vm, False)
        detach(vm, 2)
        vm.screenshot("pointer-reattached")
    else:
        point(vm, (385, 273), (378, 108))
        button(vm, True)
        button(vm, False)
        colour(vm, 125, 104, BG)
    exit_desktop(vm)
    vm.command("input")
    vm.assert_text("USB pointer transfers:")
    vm.screenshot("input-diagnostics")


def nvme_fixture(disk, temp):
    image = f"{disk}@@{FAT_START * SECTOR}"
    path = temp / "path.env"
    path.write_text("/bin\nRAM:/system/bin\n")
    subprocess.run(["mmd", "-i", image, "::/bin"], check=True)
    for source, target in (
            (path, "/path.env"),
            (ROOT / "build/user/Palette.elf", "/bin/Palette.elf"),
            (ROOT / "build/user/exit.elf", "/bin/Palette")):
        subprocess.run(["mcopy", "-i", image, source, "::" + target], check=True)


def nvme_launcher(vm):
    vm.command("mount 0")
    vm.assert_text("Mounted 0:/ read-only")
    vm.command("setpath 0:/path.env")
    wait_for(lambda: "[ PATH ] Loaded 0:/path.env" in vm.log())
    open_desktop(vm)
    launch(vm, 1)
    colour(vm, 120, 140, ORANGE)
    assert "[ ELF ] Starting 0:/bin/Palette.elf" in vm.log()
    vm.screenshot("nvme-path-precedence")
    exit_desktop(vm)


def run(path, case):
    path.mkdir(parents=True, exist_ok=True)
    usb = case != "bios"
    with tempfile.TemporaryDirectory(prefix="kernos094-") as tmp:
        args = []
        if usb:
            _, disk = prepare(Path(tmp))
            if case == "keyboard":
                nvme_fixture(disk, Path(tmp))
            args = ["-device", "qemu-xhci,id=keybus",
                    "-device", "usb-kbd,bus=keybus.0",
                    "-drive", f"if=none,id=disk,format=raw,file={disk}",
                    "-device", "nvme,drive=disk,serial=SCALLOP"]
        with RecordedVM(path, ROOT / "kernos.iso", efi=usb,
                        memory="256M" if usb else "64M",
                        machine="q35,pic=off,pit=off,i8042=off" if usb else "q35",
                        extra=args) as vm:
            dump(path / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            if usb:
                wait_for(lambda: "boot keyboard ready" in vm.log())
                assert "[ NVME ] Controller ready" in vm.log()
            measurements = keyboard(vm) if case != "hotplug" else {}
            if case != "keyboard":
                mouse(vm, usb)
            else:
                nvme_launcher(vm)
            _, width, height, bpp, pitch = framebuffer(vm)
            measurements.update(resolution=[width, height], depth=bpp, pitch=pitch,
                                canvas_pair_bytes=2 * ((width * height * 4 + 4095) // 4096) * 4096)
            dump(path / "measurements.json", measurements)
            assert "[ FATAL ]" not in vm.log() and "[ FAULT ]" not in vm.log()
        for scratch in ("screen.ppm", "vars.fd"):
            (path / scratch).unlink(missing_ok=True)
    print(case + " passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--case", action="append", choices=("keyboard", "hotplug", "bios"))
    args = parser.parse_args()
    for case in args.case or ("keyboard", "hotplug", "bios"):
        run(args.output / case, case)
