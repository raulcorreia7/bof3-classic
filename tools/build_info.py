#!/usr/bin/env python3
"""Write the build-time Git commit header embedded by --version and --build-info.

Usage: build_info.py --source-dir DIR --output HEADER [--git PATH] [--commit SHA]
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def resolve_commit(source: Path, git: str, override: str) -> str:
    if override:
        return override
    if not git:
        return "unknown"
    try:
        result = subprocess.run(
            [git, "--git-dir=.git", "rev-parse", "HEAD"],
            cwd=source,
            capture_output=True,
            text=True,
            check=False,
        )
    except OSError:
        return "unknown"
    if result.returncode != 0:
        return "unknown"
    for line in result.stdout.splitlines():
        commit = line.strip()
        if commit:
            return commit
    return "unknown"


def c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_if_changed(path: Path, text: str) -> None:
    data = text.encode("utf-8")
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        dir=path.parent, prefix=f".{path.name}.", suffix=".tmp", delete=False
    ) as temp:
        temp.write(data)
        temporary = Path(temp.name)
    try:
        os.chmod(temporary, 0o644)
        temporary.replace(path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--git", default="")
    parser.add_argument("--commit", default="")
    args = parser.parse_args(argv)
    full = resolve_commit(args.source_dir.resolve(), args.git, args.commit)
    short = full[:7] if len(full) > 7 else full
    text = (
        "// Generated at build time from Git HEAD; do not edit.\n"
        "#pragma once\n"
        f"#define BOF3_GIT_COMMIT {c_string(short)}\n"
        f"#define BOF3_GIT_COMMIT_FULL {c_string(full)}\n"
    )
    write_if_changed(args.output, text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
