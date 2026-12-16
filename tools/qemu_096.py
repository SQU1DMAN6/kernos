#!/usr/bin/env python3
"""Drive GPT root selection through the release kernel and the native CLI."""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from qemu_093 import RecordedVM, colour, dump
from qemu_094 import ACTIVE, PANEL, exit_desktop
from qemu_boot import ROOT, assert_boot, extract_iso, staged_iso, wait_for
from storage_image import FAT_START, SECTOR, prepare


def app(vm, command, status=0):
    mark = vm.log().count("[ PROCESS ] Exit PID")
    vm.command(command)
    wait_for(lambda: vm.log().count("[ PROCESS ] Exit PID") > mark)
    vm.assert_text(f"Process exited with status {status}")
    vm.press("end", pause=0.1)


def run(output):
    release = ROOT / "kernos.iso"
    with tempfile.TemporaryDirectory(prefix="kernos-096-") as temp:
        work = Path(temp)
        _, root = prepare(work / "root")
        _, extra = prepare(work / "extra")
        extra_uuid = subprocess.check_output(
            ["sfdisk", "--part-uuid", extra, "1"], text=True).strip()
        config = work / "storage.conf"
        config.write_text(f"# Secondary storage\nPARTUUID={extra_uuid} ro\n")
        fat_root = f"{root}@@{FAT_START * SECTOR}"
        subprocess.run(["mmd", "-i", fat_root, "::/config", "::/config/system"], check=True)
        subprocess.run(["mcopy", "-i", fat_root, config, "::/config/system/storage.conf"],
                       check=True)
        subprocess.run(["mmd", "-i", fat_root, "::/config/scallop"], check=True)
        wallpaper = work / "wallpaper.conf"
        wallpaper.write_text("image=default\nmode=fit\nbackground=102030\n")
        subprocess.run(["mcopy", "-i", fat_root, wallpaper,
                        "::/config/scallop/wallpaper.conf"], check=True)
        subprocess.run(["mmd", "-i", fat_root, "::/config/applications"], check=True)
        for name, body in {
            "inputpad": ('Name=Entry Test\nExec=RAM:/apps/tests/desktop_entry.elf '
                         '"from desktop metadata"\nPath=X:/\n'),
            "palette": "Hidden=true\n",
        }.items():
            descriptor = work / f"{name}.desktop"
            descriptor.write_text("[Desktop Entry]\nType=Application\n" + body)
            subprocess.run(["mcopy", "-i", fat_root, descriptor,
                            f"::/config/applications/{descriptor.name}"], check=True)
        duplicate = work / "duplicate.img"
        shutil.copyfile(root, duplicate)
        uuid = subprocess.check_output(
            ["sfdisk", "--part-uuid", root, "1"], text=True).strip()
        runtime = extract_iso(release, "/boot/runtime.tar", work / "runtime.tar")
        kernel = extract_iso(release, "/boot/kernos", work / "kernos")
        old_iso = ROOT / "evidence/evidence-v0.9/0.9.5/kernos-0.9.5.iso"
        old_client = extract_iso(old_iso, "/apps/tests/exit.elf", work / "old.elf")
        for disk in (root, duplicate):
            subprocess.run(["mcopy", "-i", f"{disk}@@{FAT_START * SECTOR}",
                            old_client, "::/Old.elf"], check=True)

        cases = (
            ("read-only", uuid, "", [root], True),
            ("reordered", uuid, " rootmode=rw", [extra, root], True),
            ("missing", "30303030-2020-1010-9090-123456789abc", "", [extra], True),
            ("duplicate", uuid, " rootmode=rw", [root, duplicate], True),
            ("invalid-mode", uuid, " rootmode=other", [root], False),
            ("legacy", uuid, "", [root], False),
        )
        for name, selected, mode, disks, efi in cases:
            opts = f" root=PARTUUID={selected}{mode}"
            image = staged_iso(work / name, kernel, lambda text: text.replace(
                "kernos runtime", f"kernos runtime{opts}", 1), runtime)
            devices = (["-device", "qemu-xhci,id=input",
                        "-device", "usb-kbd,bus=input.0"] if efi else
                       ["-boot", "order=d", "-device", "ich9-ahci,id=disks"])
            for i, disk in enumerate(disks):
                devices.extend(["-drive", f"if=none,id=d{i},format=raw,file={disk}",
                                "-device", f"nvme,drive=d{i},serial=ROOT{i}" if efi
                                else f"ide-hd,drive=d{i},bus=disks.{i}"])
            machine = "q35,pic=off,pit=off,i8042=off" if efi else "q35"
            with RecordedVM(output / name, image, efi=efi, machine=machine,
                            memory="256M", extra=devices) as vm:
                dump(vm.output / "qemu-args.json", vm.process.args)
                (vm.output / "topology.txt").write_text(vm.monitor("info qtree"))
                assert_boot(vm)
                if name in {"read-only", "reordered", "legacy"}:
                    assert "[ ROOT ] Persistent root available at X:/" in vm.log()
                    vm.command('cat "X:/SeedDir/Long Seed Name.txt"')
                    vm.assert_text("Seed FAT32 file from the host")
                    app(vm, "run X:/Old.elf", 67)
                    vm.command("write X:/Root.txt verified")
                    if name == "reordered":
                        vm.command('cat "0:/SeedDir/Long Seed Name.txt"')
                        vm.assert_text("Seed FAT32 file from the host")
                        app(vm, "run RAM:/system/bin/storage-init.elf")
                        vm.assert_text(f"[ MOUNT ] {extra_uuid.lower()} Unsupported")
                        vm.command("cat 2:/Root.txt")
                        vm.assert_text("verified")
                        app(vm, "run RAM:/apps/tests/storage_stream.elf X:/Root.bin")
                        app(vm, "run RAM:/apps/tests/storage_stream.elf X:/Omit.bin abandon")
                        vm.command("cat X:/Omit.bin")
                        vm.assert_text("File or directory not found")
                        vm.command("write RAM:/Original original")
                        app(vm, "run RAM:/apps/tests/storage_stream.elf RAM:/Original conflict")
                        vm.command("cat RAM:/Original")
                        vm.assert_text("original")
                        vm.screenshot("stream-result")
                        vm.command("scallop")
                        colour(vm, 2, 2, PANEL)
                        colour(vm, 20, 220, (16, 32, 48))
                        vm.screenshot("persistent-wallpaper")
                        vm.press("ctrl-esc")
                        colour(vm, 245, 35, ACTIVE)
                        vm.screenshot("persistent-launcher")
                        vm.press("ret")
                        wait_for(lambda: "status 0x00000049" in vm.log())
                        vm.screenshot("metadata-client-exit")
                        exit_desktop(vm)
                        vm.command("cd X:/")
                        vm.command("umount 2")
                        vm.assert_text("Resource busy")
                        vm.command("cd RAM:/")
                        vm.command("umount 2")
                        vm.assert_text("Unmounted 2:/")
                        vm.command("cd X:/")
                        vm.assert_text("Invalid or unmounted path")
                    else:
                        vm.assert_text("Read-only")
                        app(vm, "run RAM:/apps/tests/storage_stream.elf X:/Root.bin readonly")
                else:
                    message = {"missing": "File or directory not found",
                               "duplicate": "Duplicate partition UUID",
                               "invalid-mode": "Invalid arguments"}[name]
                    assert f"[ ROOT ] {message}" in vm.log()
                    vm.command("cd X:/")
                    vm.assert_text("Invalid or unmounted path")
                    vm.command("echo CLI available")
                    vm.assert_text("CLI available")
                vm.screenshot("root-result")
                assert "[ FATAL ]" not in vm.log()
            if name == "reordered":
                actual = subprocess.check_output(
                    ["mtype", "-i", fat_root, "::/Root.bin"])
                assert actual == b"".join(bytes([i]) * 4096 for i in range(40))
            for artifact in ("screen.ppm", "vars.fd"):
                (output / name / artifact).unlink(missing_ok=True)
            print(f"{name} passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args().output)
