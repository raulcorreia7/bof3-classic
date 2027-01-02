#!/usr/bin/env python3
"""Run clang-tidy across C++ translation units in a build directory with per-TU caching."""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
PROJECT_ROOTS = tuple((ROOT / folder).resolve() for folder in ("src", "tests"))
CACHE_FILENAME = ".lint-cache.json"
CACHE_VERSION = 2
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)


def _unwrap_python_clang_tidy(path: str) -> str:
    candidate = Path(path)
    try:
        if not candidate.is_file() or candidate.stat().st_size > 4096:
            return path
        first_line = candidate.read_bytes().splitlines()[0]
    except (OSError, IndexError):
        return path
    if not first_line.startswith(b"#!") or b"python" not in first_line:
        return path
    base = candidate.resolve().parent.parent
    for native in sorted(
        base.glob("lib/python*/site-packages/clang_tidy/data/bin/clang-tidy")
    ):
        if native.is_file() and os.access(native, os.X_OK):
            return str(native)
    return path


def resolve_clang_tidy() -> str:
    exe = os.getenv("CLANG_TIDY") or shutil.which("clang-tidy") or "clang-tidy"
    return _unwrap_python_clang_tidy(exe)


def is_project_cpp_source(
    source: Path, build_resolved: Path, roots: tuple[Path, ...]
) -> bool:
    if source.suffix not in (".cpp", ".cc", ".cxx"):
        return False
    if "CMakeFiles" in source.parts or any(
        part.endswith("_verify_interface_header_sets") for part in source.parts
    ):
        return False
    if build_resolved != ROOT and source.is_relative_to(build_resolved):
        return False
    return any(source.is_relative_to(root) for root in roots)


def _strip_pch_args(tokens: list[str]) -> list[str]:
    out: list[str] = []
    i = 0
    n = len(tokens)
    while i < n:
        tok = tokens[i]
        if tok in (
            "-Winvalid-pch",
            "-fpch-preprocess",
            "-fno-gnu-unique",
            "-gsplit-dwarf",
        ) or tok.startswith("-gz"):
            i += 1
            continue
        if (
            tok == "-Xclang"
            and i + 3 < n
            and tokens[i + 1] == "-include-pch"
            and tokens[i + 2] == "-Xclang"
        ):
            i += 4
            continue
        if tok == "-include" and i + 1 < n and "cmake_pch" in tokens[i + 1]:
            i += 2
            continue
        if tok.startswith("-include") and "cmake_pch" in tok:
            i += 1
            continue
        out.append(tok)
        i += 1
    return out


def _strip_pch_entry(entry: dict[str, Any]) -> tuple[dict[str, Any], bool]:
    cleaned = dict(entry)
    if "arguments" in cleaned and isinstance(cleaned["arguments"], list):
        orig = list(cleaned["arguments"])
        stripped = _strip_pch_args(orig)
        if stripped != orig:
            cleaned["arguments"] = stripped
            return cleaned, True
    elif "command" in cleaned and isinstance(cleaned["command"], str):
        orig = shlex.split(cleaned["command"])
        stripped = _strip_pch_args(orig)
        if stripped != orig:
            cleaned["command"] = shlex.join(stripped)
            return cleaned, True
    return entry, False


@contextlib.contextmanager
def cpp_compile_database(build: Path, commands: list[dict[str, Any]]) -> Iterator[Path]:
    resolved = build.resolve()
    cpp_only: list[dict[str, Any]] = []
    modified = False
    for entry in commands:
        src = (Path(entry["directory"]) / entry["file"]).resolve()
        if not is_project_cpp_source(src, resolved, PROJECT_ROOTS):
            modified = True
            continue
        cleaned, changed = _strip_pch_entry(entry)
        modified = modified or changed
        cpp_only.append(cleaned)
    if not modified:
        yield resolved
        return
    with tempfile.TemporaryDirectory(dir=resolved, prefix=".lint-db-") as tmp:
        db_dir = Path(tmp)
        (db_dir / "compile_commands.json").write_text(json.dumps(cpp_only))
        yield db_dir


def _command_map(commands: list[dict[str, Any]]) -> dict[str, str]:
    out: dict[str, str] = {}
    for raw_entry in commands:
        entry, _ = _strip_pch_entry(raw_entry)
        src = str((Path(entry["directory"]) / entry["file"]).resolve())
        cmd = entry.get("command") or " ".join(entry.get("arguments", ()))
        out[src] = cmd
    return out


def _source_files(resolved: Path, commands: list[dict[str, Any]]) -> list[str]:
    return sorted(
        {
            str(src)
            for entry in commands
            for src in [(Path(entry["directory"]) / entry["file"]).resolve()]
            if is_project_cpp_source(src, resolved, PROJECT_ROOTS)
        }
    )


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _resolve_local_include(
    inc: str, current_dir: Path, roots: tuple[Path, ...]
) -> Path | None:
    for base in (current_dir, *roots):
        candidate = (base / inc).resolve()
        if candidate.is_file() and any(
            candidate.is_relative_to(root) for root in roots
        ):
            return candidate
    return None


def _tu_fingerprint(
    source: Path,
    command: str,
    base_digest: str,
    roots: tuple[Path, ...],
    file_cache: dict[Path, tuple[str, list[Path]]],
) -> str:
    def inspect(path: Path) -> tuple[str, list[Path]]:
        cached = file_cache.get(path)
        if cached is not None:
            return cached
        raw = path.read_bytes()
        digest = _sha256_bytes(raw)
        includes: list[Path] = []
        for match in INCLUDE_RE.finditer(raw.decode("utf-8", errors="ignore")):
            target = _resolve_local_include(match.group(1), path.parent, roots)
            if target is not None:
                includes.append(target)
        entry = (digest, includes)
        file_cache[path] = entry
        return entry

    hasher = hashlib.sha256()
    hasher.update(base_digest.encode("utf-8"))
    hasher.update(b"\0")
    hasher.update(command.encode("utf-8"))
    visited: set[Path] = set()
    stack = [source]
    ordered: list[tuple[str, str]] = []
    while stack:
        cur = stack.pop()
        if cur in visited:
            continue
        visited.add(cur)
        digest, includes = inspect(cur)
        ordered.append((str(cur), digest))
        stack.extend(includes)
    for path_str, digest in sorted(ordered):
        hasher.update(b"\0")
        hasher.update(path_str.encode("utf-8"))
        hasher.update(b"=")
        hasher.update(digest.encode("utf-8"))
    return hasher.hexdigest()


def _load_cache(cache_path: Path) -> dict[str, str]:
    try:
        data = json.loads(cache_path.read_text())
        if isinstance(data, dict) and data.get("version") == CACHE_VERSION:
            entries = data.get("entries")
            if isinstance(entries, dict):
                return {str(k): str(v) for k, v in entries.items()}
    except (OSError, json.JSONDecodeError):
        pass
    return {}


def _save_cache(cache_path: Path, entries: dict[str, str]) -> None:
    payload = json.dumps({"version": CACHE_VERSION, "entries": entries}, sort_keys=True)
    tmp = cache_path.with_suffix(".tmp")
    try:
        tmp.write_text(payload)
        tmp.replace(cache_path)
    except OSError:
        pass


def changed_paths() -> list[str]:
    base = None
    for ref in ("origin/main", "HEAD^1"):
        proc = subprocess.run(
            ["git", "rev-parse", "--verify", "-q", ref],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode == 0:
            base = ref
            break
    paths: set[str] = set()
    if base:
        out = subprocess.check_output(
            ["git", "diff", "--name-only", "--diff-filter=ACMR", "-z", base, "--"],
            cwd=ROOT,
        )
        paths.update(os.fsdecode(p) for p in out.split(b"\0") if p)
    untracked = subprocess.check_output(
        ["git", "ls-files", "--others", "--exclude-standard", "-z"],
        cwd=ROOT,
    )
    paths.update(os.fsdecode(p) for p in untracked.split(b"\0") if p)
    return sorted(paths)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/linux-x64"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument(
        "--changed",
        action="store_true",
        help="lint changed standalone C++ translation units",
    )
    parser.add_argument("--files", nargs="+", default=None)
    parser.add_argument("--no-cache", action="store_true")
    args = parser.parse_args(argv)

    if args.jobs < 1:
        print("lint: --jobs must be positive", file=sys.stderr)
        return 1

    resolved = args.build.resolve()
    commands: list[dict[str, Any]] = json.loads(
        (resolved / "compile_commands.json").read_text()
    )
    if any("Unity/unity_" in str(entry.get("file", "")) for entry in commands):
        print(
            f"lint: {args.build} uses CMake UNITY_BUILD (use a non-unity preset such as build/linux-x64)",
            file=sys.stderr,
        )
        return 1
    all_sources = _source_files(resolved, commands)
    if not all_sources:
        print(
            f"lint: no C++ sources in {args.build}/compile_commands.json",
            file=sys.stderr,
        )
        return 1

    selected = (
        args.files
        if args.files is not None
        else (changed_paths() if args.changed else None)
    )
    if selected is not None:
        available = set(all_sources)
        sources = sorted(
            str((ROOT / Path(p)).resolve())
            for p in selected
            if str((ROOT / Path(p)).resolve()) in available
        )
    else:
        sources = all_sources

    if not sources:
        print("lint: 0 files, 0 with findings")
        return 0

    executable = resolve_clang_tidy()
    cache_path = resolved / CACHE_FILENAME
    use_cache = not args.no_cache
    cache_entries = _load_cache(cache_path) if use_cache else {}
    fingerprints: dict[str, str] = {}
    to_run = sources
    cached_hits = 0

    if use_cache:
        cfg_file = ROOT / ".clang-tidy"
        cfg_bytes = cfg_file.read_bytes() if cfg_file.is_file() else b""
        base_digest = _sha256_bytes(executable.encode("utf-8") + b"\0" + cfg_bytes)
        cmd_by_src = _command_map(commands)
        file_cache: dict[Path, tuple[str, list[Path]]] = {}
        to_run = []
        for source in sources:
            fp = _tu_fingerprint(
                Path(source),
                cmd_by_src.get(source, ""),
                base_digest,
                PROJECT_ROOTS,
                file_cache,
            )
            fingerprints[source] = fp
            if cache_entries.get(source) == fp:
                cached_hits += 1
            else:
                to_run.append(source)

    results: list[tuple[str, int, str]] = []
    if to_run:
        with cpp_compile_database(resolved, commands) as db_dir:

            def tidy(source: str) -> tuple[str, int, str]:
                res = subprocess.run(
                    [
                        executable,
                        "-p",
                        str(db_dir),
                        "--extra-arg=-Wno-ignored-gch",
                        "--quiet",
                        source,
                    ],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                return source, res.returncode, res.stdout + res.stderr

            with ThreadPoolExecutor(max_workers=args.jobs) as pool:
                results = list(pool.map(tidy, to_run))

    failed = [out for _, rc, out in results if rc != 0]
    if use_cache:
        for source, rc, _ in results:
            if rc == 0:
                cache_entries[source] = fingerprints[source]
            else:
                cache_entries.pop(source, None)
        _save_cache(cache_path, cache_entries)

    for out in failed:
        sys.stdout.write(out)
    cache_note = f" ({cached_hits} cached)" if cached_hits else ""
    print(f"lint: {len(sources)} files{cache_note}, {len(failed)} with findings")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
