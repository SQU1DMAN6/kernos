#!/usr/bin/env python3
"""Exercise scheduler preemption and input focus through QMP."""

import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from qemu_boot import ROOT, VM, assert_boot, wait_for


def run(root, efi):
    machine = "q35,pic=off,pit=off,i8042=off" if efi else "q35"
    devices = [
        "-device", "qemu-xhci,id=inputs",
        "-device", "usb-kbd,bus=inputs.0",
        "-device", "usb-mouse,bus=inputs.0",
    ] if efi else []
    with VM(root, ROOT / "kernos.iso", efi=efi, machine=machine,
            memory="256M", extra=devices) as guest:
        (root / "qemu-args.json").write_text(json.dumps(guest.process.args, indent=2) + "\n")
        assert_boot(guest)
        assert "[ TIMER ] Local APIC ready" in guest.log(), guest.log()
        if efi:
            wait_for(lambda: "boot keyboard ready" in guest.log() and
                     "boot pointer ready" in guest.log())
        else:
            assert "PS/2 pointer ready" in guest.log()

        def free_pages():
            guest.command("clear")
            guest.command("memi -frames")
            guest.assert_text("Free physical pages:", row=1)
            width, _, pixels = guest.screen()
            line = width * guest.glyph()[1] * 3
            return pixels[line:2 * line]

        pages = free_pages()
        guest.command("clear")
        guest.command("run RAM:/apps/tests/scheduler_probe.elf input")
        guest.assert_text("Worker entered", row=1)
        guest.assert_text("Worker entered", row=2)
        guest.assert_text("Input probe ready")
        guest.press("ctrl-alt-t")
        guest.assert_text("Control Alt T pressed")
        guest.assert_text("T released")
        assert "status 0x00000013" not in guest.log(), guest.log()
        guest.call("input-send-event", events=[
            {"type": "rel", "data": {"axis": "x", "value": 24}},
            {"type": "rel", "data": {"axis": "y", "value": 15}},
        ])
        guest.assert_text("Pointer moved")
        for state, expected in ((True, "Pointer pressed"), (False, "Pointer released")):
            guest.call("input-send-event", events=[
                {"type": "btn", "data": {"button": "left", "down": state}}
            ])
            guest.assert_text(expected)
        guest.screenshot("focused-child")
        guest.press("esc")
        guest.assert_text("Concurrent tasks and exit reporting passed")
        guest.assert_text("Process exited with status 0")
        guest.screenshot("scheduler")
        assert guest.log().count("status 0x00000013") == 2, guest.log()
        assert free_pages() == pages

        guest.command("usertest")
        guest.assert_text("Userspace protection tests passed")
        guest.command("clear")
        guest.command("kcalc 5-2")
        guest.assert_text("3", row=1)
        guest.assert_text("Process exited with status 0", row=2)
        guest.screenshot("cli")
        assert "[ FAULT ]" not in guest.log(), guest.log()
    print(f"{root.name} passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    run(args.output / "seabios-ps2", False)
    run(args.output / "ovmf-usb", True)
