#!/usr/bin/env python3
"""Fast parallel local preflight gate mirroring CI checks for bof3-classic."""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


@dataclass
class StepResult:
    name: str
    status: str  # PASS | FAIL | SKIP
    elapsed: float
    detail: str = ""
    output: str = ""


def _run_cmd(
    name: str,
    cmd: list[str],
    *,
    env: dict[str, str] | None = None,
) -> StepResult:
    t0 = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        check=False,
    )
    elapsed = time.monotonic() - t0
    if proc.returncode == 0:
        return StepResult(name, "PASS", elapsed)
    output = (proc.stdout + proc.stderr).strip()
    return StepResult(
        name, "FAIL", elapsed, detail=f"exit {proc.returncode}", output=output
    )


def _android_sdk() -> Path | None:
    candidate = Path(os.environ.get("ANDROID_HOME") or (Path.home() / "Android/sdk"))
    if (candidate / "platforms").is_dir() and (candidate / "build-tools").is_dir():
        return candidate
    return None


def _step_format(jobs: int) -> StepResult:
    return _run_cmd("format", ["make", "format", "CHECK=1", f"JOBS={jobs}"])


def _step_android_tests() -> StepResult:
    return _run_cmd(
        "android-tests",
        [sys.executable, "-m", "unittest", "discover", "-s", "android/tests"],
    )


def _step_android_java() -> StepResult:
    if not shutil.which("javac"):
        return StepResult("android-java", "SKIP", 0.0, detail="no javac")
    sdk = _android_sdk()
    if sdk is None:
        return StepResult("android-java", "SKIP", 0.0, detail="no Android SDK")
    env = os.environ.copy()
    env.setdefault("ANDROID_HOME", str(sdk))
    return _run_cmd(
        "android-java",
        [sys.executable, "android/build.py", "--check-java"],
        env=env,
    )


def _print_summary(results: list[StepResult], total: float) -> None:
    width = max((len(r.name) for r in results), default=12)
    print(f"\n{'step':<{width}}  {'status':<6}  {'time':>7}  detail")
    print(f"{'-' * width}  {'-' * 6}  {'-' * 7}  ------")
    for r in results:
        print(f"{r.name:<{width}}  {r.status:<6}  {r.elapsed:>6.2f}s  {r.detail}")
    print(f"{'-' * width}  {'-' * 6}  {'-' * 7}  ------")
    failed = sum(1 for r in results if r.status == "FAIL")
    overall = "FAIL" if failed else "PASS"
    print(f"{'total':<{width}}  {overall:<6}  {total:>6.2f}s  {failed} failed")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--preset", default="linux-dev")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument(
        "--skip-build",
        action="store_true",
        help="Run only fast non-compile checks (format, android-tests, android-java)",
    )
    args = parser.parse_args(argv)

    t_start = time.monotonic()
    results: list[StepResult] = []

    stage1_tasks = [
        lambda: _step_format(args.jobs),
        _step_android_tests,
        _step_android_java,
    ]
    with ThreadPoolExecutor(max_workers=len(stage1_tasks)) as pool:
        stage1_results = list(pool.map(lambda fn: fn(), stage1_tasks))
    results.extend(stage1_results)

    if not args.skip_build:
        build_dir = ROOT / "build" / args.preset
        if not (build_dir / "build.ninja").is_file():
            cfg = _run_cmd("configure", ["cmake", "--preset", args.preset])
            results.append(cfg)
            if cfg.status == "FAIL":
                for r in results:
                    if r.status == "FAIL" and r.output:
                        print(f"\n=== {r.name} FAILED ===\n{r.output}", file=sys.stderr)
                _print_summary(results, time.monotonic() - t_start)
                return 1
        bld = _run_cmd(
            "build", ["cmake", "--build", "--preset", args.preset, "-j", str(args.jobs)]
        )
        results.append(bld)
        if bld.status == "PASS":
            env = os.environ.copy()
            env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
            env.setdefault("SDL_AUDIO_DRIVER", "dummy")
            results.append(
                _run_cmd(
                    "ctest",
                    [
                        "ctest",
                        "--preset",
                        args.preset,
                        "--output-on-failure",
                        "-j",
                        str(args.jobs),
                    ],
                    env=env,
                )
            )
            results.append(
                _run_cmd(
                    "clang-tidy",
                    [
                        sys.executable,
                        "tools/lint.py",
                        "--build",
                        f"build/{args.preset}",
                        "--changed",
                        "--jobs",
                        str(args.jobs),
                    ],
                )
            )

    for r in results:
        if r.status == "FAIL" and r.output:
            print(f"\n=== {r.name} FAILED ===\n{r.output}", file=sys.stderr)
    _print_summary(results, time.monotonic() - t_start)
    return 1 if any(r.status == "FAIL" for r in results) else 0


if __name__ == "__main__":
    raise SystemExit(main())
