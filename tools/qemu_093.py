#!/usr/bin/env python3
"""Verify the versioned graphics and process interfaces through QEMU."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from qemu_boot import ROOT, VM, assert_boot, wait_for
from qemu_092 import free_pages, framebuffer, pixel
from storage_image import FAT_START, SECTOR, prepare


PROBE = "run RAM:/apps/tests/graphics_session_probe.elf "
CLIENT = "0:/external.elf"
GREEN = (0, 255, 0)
CYAN = (0, 255, 255)
YELLOW = (255, 255, 0)
MAGENTA = (255, 0, 255)
ORANGE = (255, 128, 0)
BASE = (16, 28, 44)
SCENE = {
    (50, 44): GREEN, (130, 44): (255, 0, 0),
    (50, 100): (0, 0, 255), (130, 100): YELLOW,
    (49, 41): GREEN, (170, 50): BASE,
}


class RecordedVM(VM):
    def __init__(self, *args, **kwargs):
        self.inputs = []
        self.started = time.monotonic()
        super().__init__(*args, **kwargs)

    def call(self, execute, **arguments):
        if (execute in ("input-send-event", "device_del") or
                execute == "human-monitor-command" and
                arguments["command-line"].startswith("sendkey")):
            self.inputs.append({
                "at_seconds": round(time.monotonic() - self.started, 4),
                "execute": execute,
                "arguments": arguments,
            })
        return super().call(execute, **arguments)

    def close(self):
        super().close()
        dump(self.output / "inputs.json", self.inputs)


def dump(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n")


def colour(vm, x, y, expected):
    try:
        wait_for(lambda: pixel(vm.screen(), x, y) == expected, timeout=8)
    except AssertionError as error:
        vm.screenshot("failed-colour")
        raise AssertionError(((x, y), pixel(vm.screen(), x, y), expected)) from error


def check_scene(vm):
    screen = vm.screen()
    actual = {}
    for (x, y), expected in SCENE.items():
        rgb = pixel(screen, x, y)
        assert rgb == expected, ((x, y), rgb, expected)
        actual[f"{x},{y}"] = rgb
    return actual


def independent_client(scratch, output):
    package = scratch / "sdk"
    for relative in (
        "kernel/include/user_abi.h", "kernel/include/graphics_api.h", "kernel/include/process_api.h",
        "kernel/include/status.h", "user/kernos.h", "user/lib/process.h",
        "user/tests/graphics_client.c", "user/start.asm", "user/link.ld",
    ):
        path = package / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / relative, path)
    commands = [
        ["clang", "-m64", "-mcmodel=large", "-mno-red-zone", "-mgeneral-regs-only",
         "-ffreestanding", "-fno-pie", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
         "-O1", "-Wall", "-Wextra", "-Werror", "-c", "user/tests/graphics_client.c",
         "-o", "client.o"],
        ["nasm", "-f", "elf64", "user/start.asm", "-o", "start.o"],
        ["ld", "-m", "elf_x86_64", "-T", "user/link.ld", "start.o", "client.o",
         "-o", "external.elf"],
        ["readelf", "-h", "-l", "external.elf"],
    ]
    with (output / "external-build.log").open("w") as log:
        for command in commands:
            print("$ " + " ".join(command), file=log, flush=True)
            subprocess.run(command, cwd=package, stdout=log, stderr=log, check=True)
    elf = package / "external.elf"
    copy = output / elf.name
    shutil.copyfile(elf, copy)
    builtin = ROOT / "build/user/graphics_client.elf"
    assert copy.read_bytes() != builtin.read_bytes(), "The external build matches the bundled ELF"
    dump(output / "external-build.json", {
        "standalone_commands": commands,
        "size": copy.stat().st_size,
        "sha256": hashlib.sha256(copy.read_bytes()).hexdigest(),
    })
    return copy


def open_probe(vm, mode, client):
    leases = vm.log().count("[ SURFACE ] Display acquired")
    vm.command("clear")
    vm.command(PROBE + mode + (" " + client if client else ""))
    vm.assert_text("Waiting for explicit surface publication")
    vm.assert_text("Client ready to publish")
    assert vm.log().count("[ SURFACE ] Display acquired") == leases
    if client:
        assert f"[ ELF ] Starting {client}" in vm.log(), vm.log()
    vm.screenshot(f"{mode}-before-publish")
    vm.press("p")
    wait_for(lambda: vm.log().count("[ SURFACE ] Display acquired") == leases + 1)
    colour(vm, 50, 44, GREEN)
    vm.screenshot(f"{mode}-composited")
    return check_scene(vm)


def keys(vm, down):
    values = ("ctrl", "alt", "t") if down else ("t", "alt", "ctrl")
    vm.call("input-send-event", events=[
        {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": key}}}
        for key in values
    ])


def pointer_input(vm, usb):
    keys(vm, True)
    colour(vm, 335, 85, MAGENTA)
    keys(vm, False)
    colour(vm, 335, 85, CYAN)
    vm.call("input-send-event", events=[
        {"type": "rel", "data": {"axis": "x", "value": 22}},
        {"type": "rel", "data": {"axis": "y", "value": 14}},
    ])
    colour(vm, 275, 85, YELLOW)
    for down, expected in ((True, GREEN), (False, CYAN)):
        vm.call("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}}
        ])
        colour(vm, 305, 85, expected)
        if down:
            vm.call("input-send-event", events=[
                {"type": "rel", "data": {"axis": "x", "value": 11}},
                {"type": "rel", "data": {"axis": "y", "value": -6}},
            ])
            colour(vm, 245, 85, ORANGE)
    if usb:
        vm.call("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": True}}
        ])
        colour(vm, 305, 85, GREEN)
        vm.call("device_del", id="session-mouse")
        wait_for(lambda: "pointer disconnected" in vm.log())
        colour(vm, 305, 85, CYAN)
        colour(vm, 365, 85, BASE)
    vm.screenshot("input-and-focus")


def update_and_finish(vm, exit_key):
    vm.press("tab")
    colour(vm, 395, 85, GREEN)
    vm.press("u")
    colour(vm, 42, 34, CYAN)
    colour(vm, 49, 41, GREEN)
    vm.screenshot("clipped-update")
    vm.press("r")
    colour(vm, 425, 85, ORANGE)
    vm.press("p")
    colour(vm, 455, 85, YELLOW)
    vm.screenshot("republished")
    vm.press("m")
    colour(vm, 475, 85, GREEN)
    vm.screenshot("enumerated-two-views")
    vm.press(exit_key)
    vm.assert_text("Graphics API v1 session checks passed")
    vm.assert_text("Process exited with status 0")
    vm.assert_text("RAM:/ =>")
    vm.screenshot("cli-restored")


def permission_check(vm, mode, trigger, code):
    open_probe(vm, mode, None)
    if trigger == "r":
        vm.press("tab")
        colour(vm, 395, 85, GREEN)
    vm.press(trigger)
    vm.assert_text("Process terminated by exception 14")
    vm.assert_text("RAM:/ =>")
    vm.screenshot(f"{mode}-fault-recovered")
    fault = re.findall(
        r"\[ USER FAULT \].*?vector 0x0+E error (0x[0-9A-F]+).*?CR2 (0x[0-9A-F]+)",
        vm.log())
    assert fault and int(fault[-1][0], 16) == code, vm.log()
    return fault[-1][1]


def close_live_client(vm, client):
    open_probe(vm, "close", client)
    vm.press("esc")
    vm.assert_text("Session closed while client was alive")
    vm.press("e")
    vm.assert_text("Graphics API v1 session checks passed")
    vm.assert_text("Process exited with status 0")
    vm.screenshot("cli-session-closed")
    assert "status 0x0000001F" in vm.log(), vm.log()


def run(output, usb):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kernos093-") as directory:
        scratch = Path(directory)
        device_args = []
        if usb:
            external = independent_client(scratch, output)
            _, disk = prepare(scratch / "disk")
            subprocess.run(["mcopy", "-i", f"{disk}@@{FAT_START * SECTOR}",
                            external, "::/external.elf"], check=True)
            device_args = [
                "-device", "qemu-xhci,id=session-input",
                "-device", "usb-kbd,bus=session-input.0",
                "-device", "usb-mouse,bus=session-input.0,id=session-mouse",
                "-drive", f"if=none,id=session-disk,format=raw,file={disk}",
                "-device", "nvme,drive=session-disk,serial=KERNOS093",
            ]
        with RecordedVM(output, ROOT / "kernos.iso", efi=usb,
                        memory="256M" if usb else "64M",
                        machine="q35,pic=off,pit=off,i8042=off" if usb else "q35",
                        extra=device_args) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            if usb:
                wait_for(lambda: "boot keyboard ready" in vm.log() and
                         "boot pointer ready" in vm.log())
                vm.command("lsdisk")
                vm.assert_text("0  NVME0  FAT32")
                vm.command("mount 0")
                vm.assert_text("Mounted 0:/")
                vm.screenshot("nvme-mounted")
                assert "[ NVME ]" in vm.log(), vm.log()
            else:
                assert "PS/2 pointer ready" in vm.log()
            memory = {"idle_before_session": free_pages(vm)}
            scene = open_probe(vm, "normal" if usb else "publisher-exit",
                               CLIENT if usb else None)
            pointer_input(vm, usb)
            update_and_finish(vm, "d" if usb else "x")
            memory["after_normal_exit"] = free_pages(vm)
            close_live_client(vm, CLIENT if usb else None)
            memory["after_explicit_session_end"] = free_pages(vm)
            if not usb:
                faults = []
                for mode, trigger, code in (
                        ("readonly", "esc", 0x07), ("nx", "esc", 0x15),
                        ("revoked", "r", 0x04), ("closed-view", "esc", 0x04)):
                    faults.append(permission_check(vm, mode, trigger, code))
                    memory["after_" + mode] = free_pages(vm)
                assert len(set(faults)) == 1, faults
            # The USB removal also frees the device context, two rings
            # and report buffer. Subsequent runs retain that new baseline.
            initial = memory["idle_before_session"]
            reclaimed = memory["after_normal_exit"]
            assert reclaimed == initial + (4 if usb else 0), memory
            assert all(value == reclaimed for key, value in memory.items()
                       if key != "idle_before_session"), memory
            vm.command("clear")
            vm.command("kcalc 5-2")
            vm.assert_text("3", row=1)
            vm.assert_text("Process exited with status 0", row=2)
            vm.screenshot("cli-calculator")
            assert "[ FATAL ]" not in vm.log() and "[ FAULT ]" not in vm.log()
            base, width, height, depth, pitch = framebuffer(vm)
            dump(output / "verification.json", {
                "resolution": [width, height],
                "depth": depth,
                "pitch": pitch,
                "framebuffer": hex(base),
                "renderer": "Scalar BGRA8888 copy plus packed framebuffer conversion",
                "free_physical_pages": memory,
                "surface_bytes_page_rounded": {
                    "display_pair": 2 * ((width * height * 4 + 4095) // 4096) * 4096,
                    "client_pair": 2 * 128 * 96 * 4,
                    "second_client_pair": 2 * 4096,
                },
                "initial_screen_pixels": scene,
            })
        for temporary in ("screen.ppm", "vars.fd"):
            (output / temporary).unlink(missing_ok=True)
    print(f"{output.name} passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    cases = ("ovmf-usb-nvme", "seabios-ps2")
    parser.add_argument("--case", action="append", choices=cases)
    args = parser.parse_args()
    for case in args.case or cases:
        run(args.output.resolve() / case, usb=case == "ovmf-usb-nvme")
