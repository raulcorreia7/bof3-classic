"""Verify bof3-classic shared game module filename, symbol boundaries, and runtime loading."""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
from pathlib import Path


def run_classic(engine: Path, args: list[str], env_extra: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    env.pop("BOF3_GAME_MODULE", None)
    env.pop("BOF3_DISC", None)
    if env_extra:
        env.update(env_extra)
    return subprocess.run(
        [str(engine), *args],
        env=env,
        capture_output=True,
        text=True,
        timeout=30,
    )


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

    missing = run_classic(
        args.engine,
        ["/tmp/no-such-disc.cue"],
        env_extra={"BOF3_GAME_MODULE": str(args.module.parent / "missing-game-module.bin")},
    )
    if missing.returncode == 0 or "failed to load game module" not in missing.stderr:
        raise RuntimeError(f"expected missing module failure, got rc={missing.returncode}: {missing.stderr!r}")

    bad_abi = run_classic(
        args.engine,
        ["/tmp/no-such-disc.cue"],
        env_extra={"BOF3_GAME_MODULE": str(args.bad_abi)},
    )
    if bad_abi.returncode == 0 or "ABI version mismatch" not in bad_abi.stderr:
        raise RuntimeError(f"expected bad ABI failure, got rc={bad_abi.returncode}: {bad_abi.stderr!r}")

    with_module = run_classic(args.engine, ["/tmp/no-such-disc.cue"])
    if with_module.returncode == 0 or "failed to load game module" in with_module.stderr:
        raise RuntimeError(
            f"expected valid module load to reach disc check, got rc={with_module.returncode}: {with_module.stderr!r}"
        )

    print("classic_game_module_runtime_test: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
