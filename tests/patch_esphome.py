#!/usr/bin/env python3
"""Patch the installed ESPHome with tests/harness/esphome-patches/.

The suites run on a patched ESPHome: see that directory's README for what each patch does.
manifest.json names the ESPHome version the patches are for and the SHA-256 of every file
they touch, before and after, so a patch lands only on the exact files it was written
against and a wrong result is caught before anything is written.

Usage:
    python tests/patch_esphome.py apply      # patch the installed ESPHome; no-op once patched
    python tests/patch_esphome.py manifest   # rewrite manifest.json from an unpatched ESPHome
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.metadata
import importlib.util
import json
import os
from pathlib import Path
import re
import sys

PATCHES = Path(__file__).resolve().parent / "harness" / "esphome-patches"
MANIFEST = PATCHES / "manifest.json"
HUNK = re.compile(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


class PatchError(Exception):
    pass


def lines(text: str) -> list[str]:
    """Split on "\\n" alone, each line keeping it: str.splitlines() also splits on
    characters a source file may carry inside a string."""
    parts = text.split("\n")
    return [p + "\n" for p in parts[:-1]] + ([parts[-1]] if parts[-1] else [])


def parse(patch: str) -> dict[str, list[tuple[int, list[str]]]]:
    """The hunks of a unified diff by the file they change, as (first old line, body)."""
    files: dict[str, list[tuple[int, list[str]]]] = {}
    hunks: list[tuple[int, list[str]]] | None = None
    rows = lines(patch)
    i = 0
    while i < len(rows):
        row = rows[i]
        i += 1
        if row.startswith("+++ "):
            path = row[4:].rstrip("\n")
            if not path.startswith("b/"):
                raise PatchError(f"unexpected file header {row!r}")
            hunks = files.setdefault(path[2:], [])
            continue
        if not row.startswith("@@"):
            continue
        match = HUNK.match(row)
        if match is None or hunks is None:
            raise PatchError(f"unexpected hunk header {row!r}")
        old = int(match[2] or 1)
        new = int(match[4] or 1)
        body: list[str] = []
        while old or new:
            if i == len(rows):
                raise PatchError(f"hunk {row.strip()} ends early")
            line = rows[i]
            i += 1
            tag = line[:1]
            if tag == " ":
                old -= 1
                new -= 1
            elif tag == "-":
                old -= 1
            elif tag == "+":
                new -= 1
            else:
                # "\ No newline at end of file" included: no patch here needs it
                raise PatchError(f"unexpected line {line!r} in hunk {row.strip()}")
            body.append(line)
        if old or new:
            raise PatchError(f"hunk {row.strip()} miscounts its lines")
        hunks.append((int(match[1]), body))
    return files


def patched(text: str, hunks: list[tuple[int, list[str]]]) -> str:
    """``text`` with ``hunks`` applied where they say, every context and removed line
    checked against it."""
    src = lines(text)
    out: list[str] = []
    pos = 0
    for start, body in hunks:
        # A hunk that removes nothing and keeps no context inserts after its line
        at = start - 1 if any(line[0] in " -" for line in body) else start
        if at < pos:
            raise PatchError(f"hunk at line {start} overlaps the one before it")
        out += src[pos:at]
        pos = at
        for line in body:
            tag, content = line[0], line[1:]
            if tag == "+":
                out.append(content)
                continue
            if pos >= len(src) or src[pos] != content:
                raise PatchError(
                    f"line {pos + 1} does not match the hunk at line {start}"
                )
            pos += 1
            if tag == " ":
                out.append(content)
    return "".join(out + src[pos:])


def sha256(text: str) -> str:
    return hashlib.sha256(text.encode()).hexdigest()


def esphome_root() -> Path:
    """The directory the installed ``esphome`` package sits in."""
    spec = importlib.util.find_spec("esphome")
    if spec is None or not spec.submodule_search_locations:
        raise PatchError("ESPHome is not installed in this Python")
    return Path(next(iter(spec.submodule_search_locations))).parent


def read(path: Path) -> str:
    return path.read_bytes().decode()


def state(text: str, hashes: dict[str, str]) -> str:
    """Whether a file is the one a patch was written against, its result, or neither."""
    digest = sha256(text)
    if digest == hashes["before"]:
        return "before"
    if digest == hashes["after"]:
        return "after"
    return "unknown"


def apply() -> None:
    manifest = json.loads(MANIFEST.read_text())
    installed = importlib.metadata.version("esphome")
    if installed != manifest["esphome"]:
        raise PatchError(
            f"the patches in {PATCHES.name}/ are for ESPHome {manifest['esphome']}, "
            f"this Python has {installed}: carry them over first "
            "(doc/DEVELOPMENT.md, Bumping ESPHome)"
        )
    root = esphome_root()
    for name, files in manifest["patches"].items():
        hunks = parse((PATCHES / name).read_text())
        if set(hunks) != set(files):
            raise PatchError(
                f"{name} changes {sorted(hunks)}, the manifest lists {sorted(files)}"
            )
        current = {path: read(root / path) for path in files}
        states = {path: state(text, files[path]) for path, text in current.items()}
        if "unknown" in states.values():
            raise PatchError(
                f"{name}: the installed files are neither the ones it was written against "
                f"nor its result: {states}"
            )
        # Per file, so a run cut off between two replaces is finished by the next one
        todo = [path for path, st in states.items() if st == "before"]
        if not todo:
            print(f"{name}: already applied")
            continue
        results = {path: patched(current[path], hunks[path]) for path in todo}
        for path, text in results.items():
            if sha256(text) != files[path]["after"]:
                raise PatchError(
                    f"{name}: {path} does not come out as the manifest says"
                )
        # Every file comes out right and is on disk before the first one is replaced
        staged = []
        for path, text in results.items():
            target = root / path
            tmp = target.with_name(target.name + ".patching")
            tmp.write_bytes(text.encode())
            staged.append((tmp, target))
        for tmp, target in staged:
            os.replace(tmp, target)
        print(f"{name}: applied to ESPHome {installed} in {root}")


def manifest() -> None:
    old = json.loads(MANIFEST.read_text())
    root = esphome_root()
    patches: dict[str, dict[str, dict[str, str]]] = {}
    for name in old["patches"]:
        files: dict[str, dict[str, str]] = {}
        for path, hunks in parse((PATCHES / name).read_text()).items():
            text = read(root / path)
            if sha256(text) == old["patches"][name].get(path, {}).get("after"):
                raise PatchError(f"{path} is patched already: reinstall ESPHome first")
            files[path] = {
                "before": sha256(text),
                "after": sha256(patched(text, hunks)),
            }
        patches[name] = files
    new = {"esphome": importlib.metadata.version("esphome"), "patches": patches}
    MANIFEST.write_text(json.dumps(new, indent=2) + "\n")
    print(f"{MANIFEST.name}: ESPHome {new['esphome']}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("command", choices=("apply", "manifest"))
    args = parser.parse_args()
    try:
        apply() if args.command == "apply" else manifest()
    except (PatchError, OSError, KeyError, ValueError) as err:
        print(f"patch_esphome: {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
