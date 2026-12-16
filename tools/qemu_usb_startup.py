#!/usr/bin/env python3
"""Replay firmware-to-Kernos keyboard handover without legacy input."""

import argparse
from pathlib import Path
import shlex
import subprocess
import tempfile
import time

from qemu_pointer import check_storage, fifo_pair, storage_options
from qemu_093 import RecordedVM, dump
from qemu_boot import ROOT, assert_boot, extract_iso, staged_iso, wait_for


PROFILES = ("default", "input-diag", "usb-diag", "no-keyboard")
MACHINE = "q35,pic=off,pit=off,i8042=off"
TOWER = [
    "-device", "pxb-pcie,id=chipset,bus=pcie.0,bus_nr=127",
    "-device", "pcie-root-port,id=usb_root,bus=chipset,slot=1",
    "-device", "qemu-xhci,id=tower,bus=usb_root",
]


def test_startup(vm, profile):
    assert_boot(vm)
    log = vm.log()
    boot = log.index("[ BOOT ] Shell prompt drawn")
    if profile == "no-keyboard":
        assert "keyboard ready" not in log[:boot]
        vm.call("device_add", driver="usb-kbd", id="late-keyboard", bus="tower.0")
        wait_for(lambda: "boot keyboard ready" in vm.log())
        vm.command("echo Attached")
        vm.assert_text("Attached")
        vm.screenshot("late-keyboard")
        return

    # Check enumeration order separately from QEMU's ability to deliver
    # keys after the prompt. The old default boot could pass the latter.
    wait_for(lambda: "Unifying paired input ready" in vm.log())
    if profile in ("input-diag", "usb-diag"):
        label = "active keyboards: 1"
        vm.assert_text(label, col=len("[ INPUT ] xHCI controllers started: 2, "))
    if profile == "usb-diag":
        vm.assert_text("[ INPUT ] I2C touchpad: disabled by boot option")


def run(output, image, binary, profile, transport=None):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kernos-startup-") as directory:
        temp = Path(directory)
        iso = image
        if profile in ("input-diag", "usb-diag"):
            runtime = extract_iso(image, "/boot/runtime.tar", temp / "runtime.tar")
            kernel = extract_iso(image, "/boot/kernos", temp / "kernos")
            grub = extract_iso(image, "/boot/grub/grub.cfg", temp / "grub.cfg").read_text()
            flags = "input-diag" if profile == "input-diag" else "input-diag no-touchpad"
            iso = staged_iso(temp, kernel, lambda _: grub.replace(
                "kernos runtime", f"kernos runtime {flags}", 1), runtime=runtime)

        extra = list(TOWER) + storage_options(temp, transport)
        serial = temp / "receiver"
        if profile != "no-keyboard":
            fifo_pair(serial)
            extra += ["-chardev", f"pipe,id=receiver,path={serial}",
                      "-device", "usb-redir,chardev=receiver,bus=tower.0,port=1"]
        with RecordedVM(output, iso, efi=True, memory="256M",
                        machine=MACHINE, extra=extra) as vm:
            dump(output / "qemu-args.json", vm.process.args)
            if profile == "no-keyboard":
                test_startup(vm, profile)
                check_storage(vm, transport)
            else:
                with (output / "receiver.log").open("w") as log, subprocess.Popen(
                        [binary, f"{serial}.out", f"{serial}.in", "unifying"],
                        stdin=subprocess.PIPE, stderr=log, text=True) as fixture:
                    packets = []

                    def send(line):
                        packets.append({"at_seconds": round(time.monotonic() - vm.started, 4),
                                        "receiver_command": line})
                        fixture.stdin.write(line + "\n")
                        fixture.stdin.flush()
                        time.sleep(0.035)

                    try:
                        wait_for(lambda: "QEMU USB redirection ready" in
                                 (output / "receiver.log").read_text())
                        send("attach")
                        assert "[ BOOT ] First terminal frame drawn" not in vm.log()
                        test_startup(vm, profile)
                        (output / "usb-topology.txt").write_text(vm.monitor("info qtree"))
                        for usage in (8, 6, 11, 18, 44, 23, 18, 26, 8, 21, 40):
                            send(f"key 0 {usage}")
                            send("key 0 0")
                        vm.assert_text("tower")
                        vm.screenshot("typed-through-unifying")
                        log_text = vm.log()
                        assert "[ FATAL ]" not in log_text and "[ FAULT ]" not in log_text
                        assert log_text.index("Unifying paired input ready") < log_text.index(
                            "[ BOOT ] Shell prompt drawn"), "Unifying input was not ready at first prompt"
                        send("key 2 0")
                        send("detach")
                        wait_for(lambda: "pointer disconnected" in vm.log())
                        send("attach")
                        wait_for(lambda: vm.log().count("Unifying paired input ready") == 2)
                        wait_for(lambda: "Keyboard endpoint receiving" in
                                 (output / "receiver.log").read_text().rsplit(
                                     "Receiver connected", 1)[-1])
                        for usage in (8, 6, 11, 18, 44, 21, 8, 6, 18, 17, 17, 8, 6, 23, 40):
                            send(f"key 0 {usage}")
                            send("key 0 0")
                        vm.assert_text("reconnect")
                        vm.screenshot("unifying-reconnected-held-key")
                        if transport:
                            controller = "[ NVME ] Controller ready" if transport == "nvme" else "[ SATA ]"
                            assert controller in vm.log(), vm.log()
                            for usage in (15, 22, 7, 12, 22, 14, 40):
                                send(f"key 0 {usage}")
                                send("key 0 0")
                            vm.assert_text("0  NVME0  FAT32" if transport == "nvme"
                                           else "0  SATA0  FAT32")
                            vm.screenshot(f"{transport}-profile-storage")
                    finally:
                        dump(output / "receiver-inputs.json", packets)
                        if fixture.poll() is None:
                            fixture.stdin.close()
                        assert fixture.wait(timeout=5) == 0
        for scratch in ("screen.ppm", "vars.fd"):
            (output / scratch).unlink(missing_ok=True)
    print(f"{profile} passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--iso", type=Path, default=ROOT / "kernos.iso")
    parser.add_argument("--storage", choices=("nvme", "ahci"))
    parser.add_argument("--case", action="append", choices=PROFILES)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="kernos-startup-fixture-") as directory:
        binary = Path(directory) / "receiver"
        flags = subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "libusbredirparser-0.5"], text=True)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        ROOT / "tools/usb_receiver_fixture.c", "-o", binary,
                        *shlex.split(flags)], check=True)
        for profile in args.case or PROFILES:
            run(args.output / profile, args.iso.resolve(), binary, profile, args.storage)
