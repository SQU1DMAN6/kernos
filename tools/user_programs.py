#!/usr/bin/env python3
"""Generate make rules and install their output at the configured flash paths."""

import argparse
import re
import shutil
import tomllib
from pathlib import Path


def parts(path):
    if not isinstance(path, str):
        raise ValueError(f"Expected a path, got {path!r}")
    names = path.split("/")
    if any(
        name in ("", ".", "..") or not re.fullmatch(r"[a-zA-Z0-9_.-]+", name)
        for name in names
    ):
        raise ValueError(f"Invalid program path {path!r}")
    return names


def programs(manifest):
    document = tomllib.loads(manifest.read_text())
    result = document["programs"]
    if not isinstance(result, dict):
        raise ValueError("Expected a [programs] table")
    names = set()
    for target, sources in result.items():
        path = parts(target)
        if path[0] == "boot" or not target.endswith(".elf") or path[-1] in names:
            raise ValueError(
                f"Program destinations must have unique ELF names outside boot/: {target}"
            )
        names.add(path[-1])
        if (
            not isinstance(sources, list)
            or not sources
            or not all(isinstance(source, str) for source in sources)
            or len(set(sources)) != len(sources)
        ):
            raise ValueError(
                f"Expected a non-empty list of unique C sources for {target}"
            )
        for source in sources:
            parts(source)
            if not source.endswith(".c"):
                raise ValueError(f"Expected a C source: {source}")
    aliases = document.get("aliases", {})
    if not isinstance(aliases, dict):
        raise ValueError("Expected an [aliases] table")
    for alias, source in aliases.items():
        if (parts(alias)[0] == "boot" or not alias.endswith(".elf") or
                alias in result or not isinstance(source, str) or source not in result):
            raise ValueError(f"Invalid program alias {alias!r}")
    return result, aliases


def make_rules(output, entries):
    rules = ["USER_ELFS :="]
    for target, sources in entries.items():
        elf = "$(BUILD)/user/" + Path(target).name
        objects = " ".join(
            "$(BUILD)/user/objects/" + source[:-2] + ".o" for source in sources
        )
        rules += [
            f"USER_ELFS += {elf}",
            f"{elf}: $(BUILD)/user/start.o {objects} user/link.ld user/programs.toml Makefile",
            "\t$(LD) -m elf_x86_64 -z max-page-size=4096 -T user/link.ld $(filter %.o,$^) -o $@",
        ]
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_suffix(".tmp")
    temporary.write_text("\n".join(rules) + "\n")
    temporary.replace(output)


def install(flash, binaries, ledger, entries):
    previous = set(ledger.read_text().splitlines()) if ledger.exists() else set()
    for target in previous | entries.keys():
        path = flash
        for name in parts(target):
            path /= name
            if path.is_symlink():
                raise ValueError(f"Generated path traverses a symlink: {path}")
        if target not in previous and path.exists():
            raise ValueError(f"Program destination is already in flash/: {target}")
    for target, program in entries.items():
        source = binaries / Path(program).name
        if not source.is_file() or not source.stat().st_size:
            raise ValueError(f"Missing or empty program: {source}")

    # Preserve ownership across clean builds and interrupted installs.
    ledger.write_text(
        "".join(path + "\n" for path in sorted(previous | entries.keys()))
    )
    for target, program in entries.items():
        source = binaries / Path(program).name
        destination = flash / target
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, destination)
    for target in previous - entries.keys():
        path = flash / target
        path.unlink(missing_ok=True)
        parent = path.parent
        while parent != flash and parent.is_dir() and not any(parent.iterdir()):
            parent.rmdir()
            parent = parent.parent
    ledger.write_text("".join(path + "\n" for path in sorted(entries)))
    applications = flash / "system/share/applications"
    if applications.is_dir():
        registry = applications / ".registry"
        if registry.is_symlink():
            raise ValueError(f"Desktop registry traverses a symlink: {registry}")
        names = sorted(path.name for path in applications.glob("*.desktop")
                       if path.is_file())
        registry.write_text("".join(name + "\n" for name in names))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    actions = parser.add_subparsers(dest="action", required=True)
    rules = actions.add_parser("make")
    rules.add_argument("output", type=Path)
    flash = actions.add_parser("install")
    flash.add_argument("flash", type=Path)
    flash.add_argument("binaries", type=Path)
    flash.add_argument("ledger", type=Path)
    args = parser.parse_args()
    entries, aliases = programs(args.manifest)
    if args.action == "make":
        make_rules(args.output, entries)
    else:
        install(args.flash, args.binaries, args.ledger,
                {target: target for target in entries} | aliases)


if __name__ == "__main__":
    main()
