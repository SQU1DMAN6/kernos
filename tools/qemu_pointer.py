#!/usr/bin/env python3
"""Test the touchpad transport and Logitech report-mode path in QEMU."""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from qemu_boot import ROOT, assert_boot, extract_iso, staged_iso, wait_for
from qemu_093 import RecordedVM, colour, dump
from qemu_094 import ACTIVE, BG, GREEN, PAD, exit_desktop, launch, open_desktop


def keyboard_options():
    return ["-device", "qemu-xhci,id=inputs", "-device", "usb-kbd,bus=inputs.0"]


def fifo_pair(path):
    os.mkfifo(f"{path}.in")
    os.mkfifo(f"{path}.out")


def run(output, efi):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kernos-i2c-") as directory:
        scratch = Path(directory)
        runtime = extract_iso(ROOT / "kernos.iso", "/boot/runtime.tar", scratch / "runtime.tar")
        iso = staged_iso(scratch, ROOT / "build/test-i2c-pointer", lambda cfg: cfg,
                         runtime=runtime)
        (output / "fixture-iso.log").write_bytes((scratch / "iso.log").read_bytes())
        serial = scratch / "com2"
        fifo_pair(serial)
        extra = ["-serial", f"pipe:{serial}"]
        if efi:
            extra += keyboard_options()
        with RecordedVM(output, iso, efi=efi, memory="256M" if efi else "64M",
                        machine="q35,pic=off,pit=off,i8042=off" if efi else "q35",
                        extra=extra) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            if efi:
                wait_for(lambda: "boot keyboard ready" in vm.log())
            assert "SYNA3132 relative pointer ready" in vm.log(), vm.log()
            injected = []
            with open(f"{serial}.in", "wb", buffering=0) as source:

                def send(keys):
                    for key in keys:
                        injected.append({"at_seconds": round(time.monotonic() - vm.started, 4),
                                         "fixture_byte": key})
                        source.write(key.encode())
                        time.sleep(0.026)

                vm.command("run RAM:/apps/tests/input_probe.elf")
                vm.assert_text("Input probe ready")
                send("ldar")
                vm.assert_text("Pointer moved")
                vm.assert_text("Pointer pressed")
                vm.assert_text("Pointer released")
                vm.press("ctrl-alt-t")
                vm.assert_text("Control Alt T pressed")
                vm.screenshot("input-probe")
                vm.press("esc")
                vm.assert_text("Process exited with status 0")

                open_desktop(vm)
                launch(vm, 0)
                colour(vm, 60, 95, PAD)
                send("llllllluuuuu")
                colour(vm, 120, 125, (8, 13, 16))
                send("d")
                colour(vm, 80, 115, GREEN)
                vm.screenshot("click-held")
                send("e")
                wait_for(lambda: "input transfer failed, retrying" in vm.log())
                colour(vm, 80, 115, (115, 146, 203))
                vm.screenshot("released-on-bus-error")
                time.sleep(0.15)
                send("iad")
                colour(vm, 80, 115, GREEN)
                send("z")
                wait_for(lambda: vm.log().count("[ I2C FIXTURE ] Relative mode selected") == 2)
                colour(vm, 80, 115, (115, 146, 203))
                send("da")
                colour(vm, 80, 115, (115, 146, 203))
                assert "SYNA3132 relative pointer ready" in vm.log()
                vm.press("alt-f4")
                colour(vm, 60, 95, BG)
                exit_desktop(vm)
                vm.command("input")
                vm.assert_text("I2C touchpad: SYNA3132 relative pointer ready")
                vm.assert_text("I2C reports:")
                vm.screenshot("i2c-diagnostics")
                dump(output / "i2c-inputs.json", injected)
                assert "[ I2C FIXTURE ] Assertion failed" not in vm.log()
                assert "[ FAULT ]" not in vm.log() and "[ FATAL ]" not in vm.log()
        for temporary in ("screen.ppm", "vars.fd"):
            (output / temporary).unlink(missing_ok=True)
    print(output.name + " passed", flush=True)


def receiver(output):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kernos-receiver-") as directory:
        scratch = Path(directory)
        serial = scratch / "receiver"
        binary = scratch / "usb-receiver"
        flags = subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "libusbredirparser-0.5"], text=True)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        ROOT / "tools/usb_receiver_fixture.c", "-o", binary,
                        *shlex.split(flags)], check=True)
        fifo_pair(serial)
        args = keyboard_options() + ["-chardev", f"pipe,id=receiver,path={serial}"]
        with (output / "receiver.log").open("w") as log, RecordedVM(
                output, ROOT / "kernos.iso", efi=True, memory="256M",
                machine="q35,pic=off,pit=off,i8042=off", extra=args) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            wait_for(lambda: "boot keyboard ready" in vm.log())
            tree = vm.monitor("info qtree")
            (output / "usb-topology.txt").write_text(tree)
            prefix = tree.split('dev: usb-storage, id "install"')[0]
            bus = re.findall(r"bus: ([^\s]+)", prefix)[-1]
            vm.call("device_del", id="install")
            time.sleep(0.35)
            vm.call("device_add", driver="usb-redir", chardev="receiver", bus=bus,
                    port="1", id="logitech")
            fixture = subprocess.Popen([binary, f"{serial}.out", f"{serial}.in"],
                                       stdin=subprocess.PIPE, stderr=log, text=True)
            injected = []
            try:
                def send(command):
                    assert fixture.poll() is None
                    injected.append({"at_seconds": round(time.monotonic() - vm.started, 4),
                                     "receiver_command": command})
                    fixture.stdin.write(command + "\n")
                    fixture.stdin.flush()
                    time.sleep(0.055)

                def attach(expected):
                    send("attach")
                    wait_for(lambda: vm.log().count("report pointer ready") == expected)
                    wait_for(lambda: (output / "receiver.log").read_text().count(
                        "Mouse endpoint receiving") == expected)

                def report(x=0, y=0, buttons=0, wheel=0, report_id=2):
                    send(f"{report_id} {buttons} {x} {y} {wheel}")

                wait_for(lambda: "QEMU USB redirection ready" in
                         (output / "receiver.log").read_text())
                attach(1)
                vm.command("run RAM:/apps/tests/input_probe.elf")
                vm.assert_text("Input probe ready")
                report(x=-235, y=132)
                report(buttons=1, wheel=-2)
                report()
                vm.assert_text("Pointer moved")
                vm.assert_text("Pointer pressed")
                vm.assert_text("Pointer released")
                vm.press("ctrl-alt-t")
                vm.assert_text("Control Alt T pressed")
                vm.screenshot("receiver-input-probe")
                vm.press("esc")
                vm.assert_text("Process exited with status 0")

                width, height = vm.screen()[:2]
                open_desktop(vm)
                launch(vm, 0)
                colour(vm, 60, 95, PAD)
                report(x=130-width//2, y=76-height//2, buttons=1)
                report(x=38, y=32, buttons=1)
                report()
                colour(vm, 125, 104, ACTIVE)
                vm.screenshot("receiver-drag")
                report(x=-18, y=47, buttons=1)
                colour(vm, 115, 145, GREEN)
                report(report_id=3)
                colour(vm, 115, 145, GREEN)
                vm.screenshot("receiver-held")
                send("detach")
                wait_for(lambda: vm.log().count("pointer disconnected") == 1)
                colour(vm, 115, 145, (115, 146, 203))
                vm.screenshot("receiver-unplugged-held")
                attach(2)
                report(x=7, y=-3, buttons=1)
                colour(vm, 115, 145, GREEN)
                report()
                colour(vm, 115, 145, (115, 146, 203))
                vm.screenshot("receiver-reconnected")
                send("detach")
                wait_for(lambda: vm.log().count("pointer disconnected") == 2)
                exit_desktop(vm)
                vm.command("input")
                vm.assert_text("USB pointer transfers:")
                vm.screenshot("receiver-diagnostics")
                assert "[ FAULT ]" not in vm.log() and "[ FATAL ]" not in vm.log()
                assert "Selected interface 0x00000001" in vm.log()
            finally:
                dump(output / "receiver-inputs.json", injected)
                fixture.stdin.close()
                assert fixture.wait(timeout=5) == 0
        for temporary in ("screen.ppm", "vars.fd"):
            (output / temporary).unlink(missing_ok=True)
    print("receiver passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--case", action="append", choices=("seabios", "ovmf", "receiver"))
    args = parser.parse_args()
    for case in args.case or ("seabios", "ovmf", "receiver"):
        output = args.output.resolve() / case
        if case == "receiver":
            receiver(output)
        else:
            run(output, case == "ovmf")
