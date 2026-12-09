#!/usr/bin/env python3
"""Stage the flash filesystem and build a reproducible hybrid GRUB ISO."""

import os
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EPOCH = 1796688000
ISO_DATE = "2026120800000000"


def runtime_archive(stage, destination):
    entries = sorted(stage.rglob("*"))
    with tarfile.open(destination, "w", format=tarfile.USTAR_FORMAT) as archive:
        for source in entries:
            if source.is_symlink() or not (source.is_file() or source.is_dir()):
                raise ValueError(f"Unsupported flash entry {source.relative_to(stage)}")
            entry = archive.gettarinfo(source, source.relative_to(stage).as_posix())
            entry.uid = entry.gid = 0
            entry.uname = entry.gname = ""
            entry.mtime = EPOCH
            entry.mode = 0o755 if entry.isdir() else 0o644
            if entry.isfile():
                with source.open("rb") as contents:
                    archive.addfile(entry, contents)
            else:
                archive.addfile(entry)


def build(grub, hostcc, output, boot, build_dir, flash):
    required = [
        boot / "kernos",
        boot / "grub/grub.cfg",
    ]
    for path in required:
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing or empty flash file {path}")
    build_dir.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(prefix="flash-", dir=build_dir) as directory:
        stage = Path(directory) / "flash"
        shutil.copytree(flash, stage, symlinks=True)
        if (stage / "boot").exists() or (stage / "boot").is_symlink():
            raise ValueError("flash/boot is reserved for generated boot files")
        archive = stage.parent / "runtime.tar"
        runtime_archive(stage, archive)
        (stage / "boot/grub").mkdir(parents=True)
        shutil.copyfile(boot / "kernos", stage / "boot/kernos")
        shutil.copyfile(boot / "grub/grub.cfg", stage / "boot/grub/grub.cfg")
        archive.replace(stage / "boot/runtime.tar")
        clock = stage.parent.resolve() / "iso_time.so"
        subprocess.run(
            [
                *shlex.split(hostcc),
                "-shared",
                "-fPIC",
                f"-DKERNOS_BUILD_EPOCH={EPOCH}",
                ROOT / "tools/iso_time.c",
                "-o",
                clock,
            ],
            check=True,
        )
        env = os.environ | {
            "LC_ALL": "C",
            "TZ": "UTC",
            "SOURCE_DATE_EPOCH": str(EPOCH),
            "LD_PRELOAD": str(clock),
        }
        temporary_iso = stage.parent / "kernos.iso"
        subprocess.run(
            [
                grub,
                f"--modification-date={ISO_DATE}",
                "--set_all_file_dates",
                ISO_DATE,
                "-o",
                temporary_iso,
                stage,
            ],
            check=True,
            env=env,
        )
        shutil.copyfile(temporary_iso, output)


if __name__ == "__main__":
    grub_tool, hostcc, iso, boot_files, workspace, flash = sys.argv[1:]
    build(
        grub_tool,
        hostcc,
        Path(iso),
        Path(boot_files),
        Path(workspace),
        Path(flash),
    )
