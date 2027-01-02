"""Verify bof3-classic shared game module filename, symbol boundaries, and runtime loading."""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
from pathlib import Path


def check_startup(engine: Path, expected: str, module: Path | None = None) -> None:
    env = os.environ.copy()
    env.pop("BOF3_GAME_MODULE", None)
    env.pop("BOF3_DISC", None)
    if module is not None:
        env["BOF3_GAME_MODULE"] = str(module)
    result = subprocess.run(
        [str(engine), str(engine.parent / "no-such-disc.cue")],
        env=env,
        capture_output=True,
        text=True,
        timeout=30,
    )
    # A sanitizer can fail at unload after the expected diagnostic was printed.
    if result.returncode != 2 or expected not in result.stderr:
        raise RuntimeError(f"expected exit 2 with {expected!r}, got rc={result.returncode}: {result.stderr}")


def check_symbols(engine: Path, module: Path) -> None:
    nm = shutil.which("nm")
    if nm is None:
        return
    exe_out = subprocess.check_output([nm, "--defined-only", "-C", str(engine)], text=True)
    mod_out = subprocess.check_output([nm, "--defined-only", "-C", str(module)], text=True)
    if not exe_out.strip() and not mod_out.strip():
        # Stripped Release builds have no symbol table; runtime loading is still checked below.
        return
    for sym in ("SYS_Main", "g_EmiSlotLbas", "bof3::GameDescriptor"):
        if re.search(rf"\b_?{re.escape(sym)}\b", exe_out):
            raise RuntimeError(f"{engine.name} must not define game symbol {sym}")

    for sym in ("ClassicGameModuleInit", "SYS_Main"):
        if not re.search(rf"\b_?{re.escape(sym)}\b", mod_out):
            raise RuntimeError(f"{module.name} must define {sym}")
    for sym in ("machine::Machine::Create", "host::CreateSdlPlatform"):
        if re.search(rf"\b{re.escape(sym)}\b", mod_out):
            raise RuntimeError(f"{module.name} must not duplicate runtime symbol {sym}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--module", required=True, type=Path)
    parser.add_argument("--bad-abi", required=True, type=Path)
    args = parser.parse_args()

    if args.module.name not in ("game.so", "game.dylib", "game.dll"):
        raise RuntimeError(f"unexpected Classic game module filename: {args.module.name}")

    check_symbols(args.engine, args.module)

    check_startup(args.engine, "failed to load game module", args.module.parent / "missing-game-module.bin")
    check_startup(args.engine, "ABI version mismatch", args.bad_abi)
    check_startup(args.engine, "No valid Breath of Fire III")

    print("classic_game_module_runtime_test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
