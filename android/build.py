"""Package the Classic SDL3 Android activity using only the installed Android SDK and NDK."""

import argparse
import os
import re
import subprocess
import tempfile
import zipfile
from pathlib import Path
from typing import NamedTuple

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
EDITION = "classic"
KEYSTORE_PASSWORD_ENV = "BOF3_ANDROID_KEYSTORE_PASS"
TEST_PASSWORD = "android"


class AndroidSdk(NamedTuple):
    tools: Path
    platform: Path
    target_api: int


class Signing(NamedTuple):
    keystore: Path
    password: str
    suffix: str


SDL = ROOT / "third_party/SDL/android-project/app/src/main/java"


def run(*args):
    subprocess.run(args, check=True)


def _version_key(name: str) -> tuple[int, ...]:
    parts = [int(token) for token in re.findall(r"\d+", name)]
    return tuple(parts) if parts else (0,)


def find_ndk_strip(ndk: Path) -> Path:
    prebuilt_root = ndk / "toolchains/llvm/prebuilt"
    if not prebuilt_root.is_dir():
        raise FileNotFoundError(f"NDK prebuilt directory not found: {prebuilt_root}")
    for host_dir in sorted(prebuilt_root.iterdir()):
        if not host_dir.is_dir():
            continue
        for binary in ("llvm-strip", "llvm-strip.exe"):
            candidate = host_dir / "bin" / binary
            if candidate.is_file():
                return candidate
    raise FileNotFoundError(f"No llvm-strip found under {prebuilt_root}")


def find_build_tools(sdk: Path) -> Path:
    root = sdk / "build-tools"
    if not root.is_dir():
        raise FileNotFoundError(f"Android build-tools directory not found: {root}")
    candidates = [
        entry
        for entry in root.iterdir()
        if entry.is_dir()
        and ((entry / "aapt2").is_file() or (entry / "aapt2.exe").is_file())
    ]
    if not candidates:
        raise FileNotFoundError(f"No usable build-tools version found under {root}")
    return max(candidates, key=lambda entry: (_version_key(entry.name), entry.name))


def find_platform_jar(sdk: Path) -> tuple[Path, int]:
    root = sdk / "platforms"
    if not root.is_dir():
        raise FileNotFoundError(f"Android platforms directory not found: {root}")
    candidates: list[tuple[int, Path]] = []
    for entry in root.iterdir():
        match = re.fullmatch(r"android-(\d+)", entry.name)
        jar = entry / "android.jar"
        if match and jar.is_file():
            candidates.append((int(match.group(1)), jar))
    if not candidates:
        raise FileNotFoundError(f"No android.jar found under {root}")
    api_level, jar_path = max(candidates, key=lambda item: item[0])
    return jar_path, api_level


def commit(repo):
    """Return the checked-out commit of repo, marked when it has local changes."""

    def git(*args):
        return subprocess.run(
            ["git", "-C", repo, *args], check=True, capture_output=True, text=True
        ).stdout.strip()

    try:
        head = git("rev-parse", "HEAD")
        return head + (
            "-dirty" if git("status", "--porcelain", "--untracked-files=no") else ""
        )
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def version_code(project: str, version: str) -> int:
    """Order development, numbered candidates and stable APKs within each CMake version."""
    major, minor, patch = map(int, project.split("."))
    if not (0 <= major <= 20 and 0 <= minor < 1000 and 0 <= patch < 1000):
        raise ValueError(
            f"Project version outside Android versionCode range: {project}"
        )
    base = (major * 1_000_000 + minor * 1_000 + patch) * 100
    if version == project:
        return base + 99
    if version == f"{project}-dev" or re.fullmatch(r"[0-9a-f]{12}", version):
        return base + 1
    candidate = re.fullmatch(rf"{re.escape(project)}-rc\.(0|[1-9][0-9]*)", version)
    if candidate and int(candidate[1]) <= 96:
        return base + 2 + int(candidate[1])
    raise ValueError(f"Unsupported Android package version {version} for {project}")


def compile_android(work, sdk: AndroidSdk, api, project, version):
    tools, platform, target_api = sdk
    stem = f"bof3-{EDITION}"
    apk = work / f"{stem}.apk"
    gen = work / "gen"
    gen.mkdir()
    res_dir = HERE / "res"
    link_args = [
        tools / "aapt2",
        "link",
        "-I",
        platform,
        "--manifest",
        HERE / "AndroidManifest.xml",
        "--version-code",
        str(version_code(project, version)),
        "--version-name",
        version,
        "--min-sdk-version",
        api,
        "--target-sdk-version",
        str(target_api),
        "--java",
        gen,
        "-o",
        apk,
    ]
    if res_dir.is_dir():
        res_zip = work / "res.zip"
        run(tools / "aapt2", "compile", "--dir", res_dir, "-o", res_zip)
        link_args.append(res_zip)
    run(*link_args)
    dex(work, tools, platform, api, gen)
    return apk


def dex(work, tools, platform, api, gen):
    classes = work / "classes"
    classes.mkdir()
    run(
        "javac",
        "--release",
        "11",
        "-encoding",
        "UTF-8",
        "-classpath",
        platform,
        "-d",
        classes,
        *sorted(SDL.rglob("*.java")),
        *sorted(HERE.glob("*.java")),
        *sorted(gen.rglob("*.java")),
    )
    archive = work / "classes.jar"
    run("jar", "cf", archive, "-C", classes, ".")
    run(tools / "d8", "--min-api", api, "--lib", platform, "--output", work, archive)


def package(
    build,
    work,
    apk,
    tools,
    abi,
    signing,
    version,
    source,
):
    stem = f"bof3-{EDITION}"
    strip = find_ndk_strip(Path(os.environ["ANDROID_NDK_HOME"]))
    with zipfile.ZipFile(apk, "a", compression=zipfile.ZIP_DEFLATED) as out:
        out.write(work / "classes.dex", "classes.dex")
        # The game module is linked into the Classic library, so both notices apply.
        for notice in ("NOTICE", "NOTICE-game"):
            out.write(ROOT / notice, f"assets/{notice}")
        out.writestr("assets/SOURCE", f"edition={EDITION}\nversion={version}\n{source}")
        for lib in ("libSDL3.so", f"lib{stem}.so"):
            run(strip, "--strip-unneeded", "-o", work / lib, build / "lib" / lib)
            out.write(work / lib, f"lib/{abi}/{lib}")
    aligned = build / f"{stem}-{abi}-unsigned.apk"
    run(tools / "zipalign", "-f", "-P", "16", "4", apk, aligned)
    run(tools / "zipalign", "-c", "-P", "16", "4", aligned)
    print(aligned)
    if signing:
        signed = build / f"{stem}-{abi}-{signing.suffix}.apk"
        run(
            tools / "apksigner",
            "sign",
            "--ks",
            signing.keystore,
            "--ks-pass",
            signing.password,
            "--v4-signing-enabled",
            "false",
            "--out",
            signed,
            aligned,
        )
        run(tools / "apksigner", "verify", "--verbose", signed)
        print(signed)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "build", nargs="?", type=Path, help="Android CMake build directory"
    )
    parser.add_argument(
        "--check-java",
        action="store_true",
        help="Compile AndroidManifest.xml, res/, Java sources, and DEX without needing an NDK build",
    )
    sign = parser.add_mutually_exclusive_group()
    sign.add_argument(
        "--test-sign", action="store_true", help="Sign test APKs with a disposable key"
    )
    sign.add_argument(
        "--keystore",
        type=Path,
        help=f"Sign release APKs with this keystore and the password in {KEYSTORE_PASSWORD_ENV}",
    )
    args = parser.parse_args(argv)
    if not args.check_java and args.build is None:
        parser.error("build directory is required unless --check-java is specified")
    root = Path(os.environ.get("ANDROID_HOME") or (Path.home() / "Android/sdk"))
    if not root.is_dir():
        parser.error(f"Android SDK not found at {root}. Set ANDROID_HOME.")
    sdk = AndroidSdk(find_build_tools(root), *find_platform_jar(root))
    if args.check_java:
        with tempfile.TemporaryDirectory(prefix="bof3-android-java-check-") as temp:
            compile_android(Path(temp), sdk, "24", "0.0.0", "0.0.0-dev")
        print(
            f"OK: Android resources, manifest, Java, and DEX compiled (targetSdk={sdk.target_api})"
        )
        return
    try:
        build_apk(args, sdk)
    except ValueError as error:
        parser.error(str(error))


def build_apk(args, sdk: AndroidSdk):
    build = args.build.resolve()
    cache = {
        line.split(":", 1)[0]: line.split("=", 1)[1]
        for line in (build / "CMakeCache.txt").read_text().splitlines()
        if "=" in line and not line.startswith(("#", "//"))
    }
    if cache.get("BOF3_ANDROID_APP") != "ON":
        raise ValueError("Configure -DBOF3_ANDROID_APP=ON and build Classic first.")
    api = cache["ANDROID_PLATFORM"].removeprefix("android-")
    abi = cache["ANDROID_ABI"]
    if abi not in ("arm64-v8a", "x86_64") or int(api) < 24:
        raise ValueError("Use arm64-v8a or x86_64 and API 24 or newer.")
    project = cache["CMAKE_PROJECT_VERSION"]
    version = cache.get("BOF3_PACKAGE_VERSION") or project + "-dev"
    with tempfile.TemporaryDirectory(dir=build) as temp:
        work = Path(temp)
        apk = compile_android(work, sdk, api, project, version)
        signing = None
        if args.keystore:
            if KEYSTORE_PASSWORD_ENV not in os.environ:
                raise ValueError(
                    f"Set {KEYSTORE_PASSWORD_ENV} to sign with --keystore."
                )
            signing = Signing(
                args.keystore.resolve(), f"env:{KEYSTORE_PASSWORD_ENV}", "release"
            )
        elif args.test_sign:
            signing = Signing(work / "test.p12", f"pass:{TEST_PASSWORD}", "test")
            run(
                "keytool",
                "-genkeypair",
                "-keystore",
                signing.keystore,
                "-alias",
                "test",
                "-storepass",
                TEST_PASSWORD,
                "-keypass",
                TEST_PASSWORD,
                "-keyalg",
                "RSA",
                "-keysize",
                "2048",
                "-validity",
                "30",
                "-dname",
                "CN=Disposable Android Test",
            )
        decomp = (
            cache.get("BOF3_DECOMP_DIR")
            or cache.get("FETCHCONTENT_SOURCE_DIR_DECOMP")
            or ROOT / "third_party/bof3-decomp"
        )
        source = f"port={commit(ROOT)}\ndecomp={commit(decomp)}\n"
        package(build, work, apk, sdk.tools, abi, signing, version, source)


if __name__ == "__main__":
    main()
