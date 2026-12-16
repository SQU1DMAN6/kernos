#!/usr/bin/env python3
"""Exercise the protected administrator flow with real keyboard input."""

import argparse
import hashlib
from pathlib import Path
import re
import secrets
import string
import subprocess
import tempfile
import time

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import PANEL, launch
from qemu_096_terminal import shown
from qemu_boot import ROOT, VM, assert_boot, extract_iso, staged_iso, wait_for
from storage_image import FAT_START, SECTOR, prepare


class AdminVM(RecordedVM):
    private_input = False

    def call(self, execute, **arguments):
        if self.private_input:
            return VM.call(self, execute, **arguments)
        return super().call(execute, **arguments)

    def secret(self, value):
        self.inputs.append({
            "at_seconds": round(time.monotonic() - self.started, 4),
            "execute": "redacted-secret-input",
        })
        self.private_input = True
        try:
            self.type(value, pause=0.06)
        finally:
            self.private_input = False
        self.press("ret")

    def prompt(self, name):
        colour(self, 1, 1, (16, 26, 44))
        self.screenshot(name)


def prepare_root(work, disk, mode):
    guid = subprocess.check_output(
        ["sfdisk", "--part-uuid", disk, "1"], text=True).strip()
    release = ROOT / "kernos.iso"
    archive = extract_iso(release, "/boot/runtime.tar", work / "runtime.tar")
    kernel = extract_iso(release, "/boot/kernos", work / "kernos")
    return staged_iso(work, kernel, lambda cfg: cfg.replace(
        "kernos runtime", f"kernos runtime root=PARTUUID={guid} rootmode={mode}", 1),
        archive)


def verifier(disk, password):
    fat = f"{disk}@@{FAT_START * SECTOR}"
    record = subprocess.check_output(
        ["mtype", "-i", fat, "::/config/system/admin/VERIFY.BIN"])
    assert len(record) == 56 and record[:8] == b"KADM\x01\x01\x00\x00"
    salt = record[8:24]
    assert record[24:] == hashlib.pbkdf2_hmac(
        "sha256", password.encode("ascii"), salt, 600000)
    return salt


def run(output):
    password = "".join(secrets.choice(string.ascii_lowercase) for _ in range(20))
    rotated = "".join(secrets.choice(string.ascii_lowercase) for _ in range(20))
    with tempfile.TemporaryDirectory(prefix="kernos-admin-") as directory:
        work = Path(directory)
        _, disk = prepare(work / "storage")
        iso = prepare_root(work, disk, "rw")
        devices = ["-device", "qemu-xhci,id=input", "-device", "usb-kbd,bus=input.0",
                   "-drive", f"if=none,id=disk,format=raw,file={disk}",
                   "-device", "nvme,drive=disk,serial=ADMIN"]
        profile = dict(efi=True, memory="256M", machine="q35,pic=off,pit=off,i8042=off",
                       extra=devices)
        with AdminVM(output / "provision", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("admin setup")
            vm.prompt("provision")
            vm.secret(password)
            time.sleep(0.4)
            vm.screenshot("confirm-password")
            vm.secret(password)
            vm.assert_text("Administrator password configured")
            for command in (
                "cat X:/config/system/admin/VERIFY.BIN",
                "write 0:/CONFIG/SYSTEM/ADMIN/verify.bin replaced",
                "rmdir 0:/CONFIG/SYSTEM/ADMIN",
                "rm -r X:/config",
                "mv X:/config/system X:/config/moved",
            ):
                vm.command(command)
                vm.assert_text("Access denied")
            vm.screenshot("protected-root")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0
        original_salt = verifier(disk, password)

        with AdminVM(output / "approval", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("admin password")
            vm.prompt("verify-before-rotation")
            vm.secret(password)
            time.sleep(1.5)
            vm.secret(rotated)
            time.sleep(0.4)
            vm.secret(rotated)
            vm.assert_text("Administrator password rotated")
            vm.command("scallop --no-wallpaper")
            colour(vm, 2, 2, PANEL)
            vm.press("ctrl-alt-t")
            shown(vm, "Kernos graphical terminal")
            launch(vm, 3)
            shown(vm, "Protected process")
            vm.press("delete")
            assert "[ ADMIN ] Awaiting" not in vm.log()
            vm.screenshot("protected-task")
            vm.press("down")
            shown(vm, "Delete to request termination")
            vm.press("delete")
            shown(vm, "Request termination?")
            vm.press("ret")
            shown(vm, "Press Ctrl+Alt+F12")
            vm.screenshot("approval-pending")
            vm.press("ctrl-alt-f12")
            vm.prompt("attention")
            vm.secret("disposablewronganswer")
            shown(vm, "Access denied")
            wait_for(lambda: "[ ADMIN ] Denied" in vm.log())
            vm.press("delete")
            vm.press("ret")
            shown(vm, "Wait before retrying")
            vm.screenshot("rate-limited")
            time.sleep(3.1)
            vm.press("delete")
            vm.press("ret")
            shown(vm, "Press Ctrl+Alt+F12")
            vm.press("ctrl-alt-f12")
            vm.prompt("attention-retry")
            vm.secret(rotated)
            shown(vm, "exit confirmed")
            vm.screenshot("exit-confirmed")
            assert re.search(r"Administrator terminated PID 0x[0-9A-F]+", vm.log())
            vm.press("esc")

            launch(vm, 5)
            shown(vm, "Desktop scale")
            vm.press("3")
            shown(vm, "P Shut down")
            vm.press("p")
            shown(vm, "Shut down?")
            vm.press("ret")
            shown(vm, "Press Ctrl+Alt+F12")
            vm.press("ctrl-alt-f12")
            vm.prompt("shutdown-approval")
            vm.press("esc")
            shown(vm, "Operation cancelled")
            vm.press("p")
            vm.press("ret")
            shown(vm, "Press Ctrl+Alt+F12")
            vm.press("ctrl-alt-t")
            shown(vm, "Kernos graphical terminal")
            wait_for(lambda: vm.log().count("[ ADMIN ] Cancelled") == 2)
            vm.press("ctrl-alt-f12")
            shown(vm, "Kernos graphical terminal")
            vm.press("alt-f4")
            shown(vm, "Operation cancelled")
            vm.screenshot("approval-cancelled-on-focus-loss")
            vm.press("p")
            vm.press("ret")
            shown(vm, "Press Ctrl+Alt+F12")
            vm.press("ctrl-alt-f12")
            vm.prompt("shutdown-confirm")
            vm.secret(rotated)
            assert vm.process.wait(timeout=10) == 0
            assert "Approved shutdown" in vm.log()

        assert verifier(disk, rotated) != original_salt

        readonly = work / "readonly"
        readonly.mkdir()
        ro_iso = prepare_root(readonly, disk, "ro")
        with AdminVM(output / "readonly", ro_iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("admin password")
            vm.assert_text("Read-only")
            vm.screenshot("readonly-rotation")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0
        fat = f"{disk}@@{FAT_START * SECTOR}"
        invalid = work / "invalid.bin"
        invalid.write_bytes(b"invalid verifier")
        subprocess.run(["mcopy", "-o", "-i", fat, invalid,
                        "::/config/system/admin/VERIFY.BIN"], check=True)
        with AdminVM(output / "malformed", iso, **profile) as vm:
            dump(vm.output / "qemu-args.json", vm.process.args)
            assert_boot(vm)
            vm.command("admin setup")
            vm.assert_text("Invalid on-disk structure")
            vm.screenshot("malformed-verifier-denied")
            vm.command("poweroff")
            assert vm.process.wait(timeout=10) == 0
    for name in ("provision", "approval", "readonly", "malformed"):
        for path in ("vars.fd", "screen.ppm"):
            (output / name / path).unlink(missing_ok=True)
    print("Provision, rotation, privacy, protected targets, approval and shutdown passed",
          flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
