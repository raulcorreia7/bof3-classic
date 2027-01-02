"""Unit tests for Android SDK/NDK discovery, Material XML resources, and packaging."""

from __future__ import annotations

import importlib.util
import os
import re
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path
from unittest import mock

ANDROID_DIR = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("android_build", ANDROID_DIR / "build.py")
assert SPEC is not None and SPEC.loader is not None
android_build = importlib.util.module_from_spec(SPEC)
sys.modules["android_build"] = android_build
SPEC.loader.exec_module(android_build)

_JNI_TYPES = {
    "boolean": "Z",
    "byte": "B",
    "char": "C",
    "short": "S",
    "int": "I",
    "long": "J",
    "float": "F",
    "double": "D",
    "void": "V",
    "String": "Ljava/lang/String;",
}


def _java_type_to_jni(java_type: str) -> str:
    java_type = java_type.strip()
    dims = 0
    while java_type.endswith("[]"):
        dims += 1
        java_type = java_type[:-2].strip()
    if java_type not in _JNI_TYPES:
        raise AssertionError(f"Unsupported Java type for JNI descriptor: {java_type!r}")
    return "[" * dims + _JNI_TYPES[java_type]


def _parse_java_method_descriptor(
    source: str, pattern: str, *, is_ctor: bool = False
) -> str:
    match = re.search(pattern, source, re.DOTALL)
    if match is None:
        raise AssertionError(f"Java signature not found for pattern: {pattern!r}")
    params_raw = match.group("params").strip()
    params = []
    if params_raw:
        for param in params_raw.split(","):
            tokens = [t for t in param.strip().split() if t != "final"]
            if len(tokens) < 2:
                raise AssertionError(f"Malformed Java parameter: {param!r}")
            params.append(_java_type_to_jni(" ".join(tokens[:-1])))
    ret = "V" if is_ctor else _java_type_to_jni(match.group("ret"))
    return f"({''.join(params)}){ret}"


def _extract_jni_bridge_descriptors(bridge_source: str) -> dict[str, str]:
    return {
        m.group("name"): m.group("desc")
        for m in re.finditer(
            r'GetMethodID\s*\(\s*\w+\s*,\s*"(?P<name>[^"]+)"\s*,\s*"(?P<desc>[^"]+)"\s*\)',
            bridge_source,
        )
    }


def _extract_native_disc_descriptors(java_source: str) -> tuple[str, dict[str, str]]:
    pkg_match = re.search(r"^\s*package\s+([\w.]+)\s*;", java_source, re.MULTILINE)
    if pkg_match is None:
        raise AssertionError("Package declaration not found in NativeDisc.java")
    status_cls = f"{pkg_match.group(1).replace('.', '/')}/NativeDisc$Status"

    progress_body = re.search(
        r"interface\s+Progress\s*\{(?P<body>[^}]*)\}", java_source
    )
    if progress_body is None:
        raise AssertionError("interface Progress not found in NativeDisc.java")
    status_body = re.search(
        r"static\s+final\s+class\s+Status\s*\{(?P<body>.*?)\n    \}",
        java_source,
        re.DOTALL,
    )
    if status_body is None:
        raise AssertionError("static final class Status not found in NativeDisc.java")

    descriptors = {
        "<init>": _parse_java_method_descriptor(
            status_body.group("body"),
            r"\bStatus\s*\((?P<params>[^)]*)\)\s*\{",
            is_ctor=True,
        ),
        "onProgress": _parse_java_method_descriptor(
            progress_body.group("body"),
            r"\b(?P<ret>[\w\[\]]+)\s+onProgress\s*\((?P<params>[^)]*)\)\s*;",
        ),
        "isCancelled": _parse_java_method_descriptor(
            progress_body.group("body"),
            r"\b(?P<ret>[\w\[\]]+)\s+isCancelled\s*\((?P<params>[^)]*)\)\s*;",
        ),
    }
    return status_cls, descriptors


class AndroidBuildTest(unittest.TestCase):
    def test_find_ndk_strip_across_host_layouts(self) -> None:
        cases = (
            ("linux-x86_64", "llvm-strip"),
            ("darwin-x86_64", "llvm-strip"),
            ("windows-x86_64", "llvm-strip.exe"),
        )
        for host, binary in cases:
            with self.subTest(host=host), tempfile.TemporaryDirectory() as tmp:
                ndk = Path(tmp) / "ndk"
                expected = ndk / "toolchains/llvm/prebuilt" / host / "bin" / binary
                expected.parent.mkdir(parents=True)
                expected.write_bytes(b"")
                self.assertEqual(android_build.find_ndk_strip(ndk), expected)

    def test_find_latest_build_tools_and_platform(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "sdk"
            for ver in ("34.0.0", "35.0.0", "36.1.0"):
                tool = sdk / "build-tools" / ver / "aapt2"
                tool.parent.mkdir(parents=True)
                tool.write_bytes(b"")
            (sdk / "build-tools" / "99.0.0").mkdir(parents=True)
            self.assertEqual(
                android_build.find_build_tools(sdk), sdk / "build-tools/36.1.0"
            )

            for api in (34, 35, 36):
                jar = sdk / "platforms" / f"android-{api}" / "android.jar"
                jar.parent.mkdir(parents=True)
                jar.write_bytes(b"")
            (sdk / "platforms/android-99").mkdir(parents=True)
            self.assertEqual(
                android_build.find_platform_jar(sdk),
                (sdk / "platforms/android-36/android.jar", 36),
            )

    def test_manifest_is_classic_with_optional_vulkan_and_splash(self) -> None:
        manifest = (ANDROID_DIR / "AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertNotIn("android:versionCode", manifest)
        self.assertNotIn("android:versionName", manifest)
        self.assertIn('package="org.bof3.port.classic"', manifest)
        self.assertIn('android:label="BoF3 Classic"', manifest)
        self.assertIn('android:enableOnBackInvokedCallback="true"', manifest)
        self.assertIn('android:icon="@mipmap/ic_launcher"', manifest)
        self.assertIn('android:roundIcon="@mipmap/ic_launcher_round"', manifest)
        self.assertIn('android:banner="@drawable/tv_banner"', manifest)
        self.assertIn('android:theme="@style/Theme.Bof3Classic"', manifest)
        self.assertIn('android:theme="@style/Theme.Bof3Classic.Launch"', manifest)
        self.assertIn(
            'android:name="android.hardware.vulkan.version" android:version="0x00400000" android:required="false"',
            manifest,
        )
        self.assertIn(
            '<uses-feature android:glEsVersion="0x00020000" android:required="false" />',
            manifest,
        )
        self.assertNotIn("EDITION", manifest)

    def test_material_xml_resources_and_layouts(self) -> None:
        expected_xml = (
            "color/btn_primary_text.xml",
            "color/btn_secondary_text.xml",
            "drawable/bg_badge_gold.xml",
            "drawable/bg_badge_info.xml",
            "drawable/bg_badge_ok.xml",
            "drawable/bg_badge_warn.xml",
            "drawable/bg_banner_err.xml",
            "drawable/bg_banner_ok.xml",
            "drawable/bg_card.xml",
            "drawable/bg_card_elevated.xml",
            "drawable/bg_emblem.xml",
            "drawable/bg_page.xml",
            "drawable/bg_progress.xml",
            "drawable/bg_tile.xml",
            "drawable/btn_pill.xml",
            "drawable/btn_pill_selected.xml",
            "drawable/btn_primary.xml",
            "drawable/btn_secondary.xml",
            "drawable/ic_launcher_bg.xml",
            "drawable/ic_launcher_fg.xml",
            "drawable/ic_launcher_monochrome.xml",
            "drawable/splash_screen.xml",
            "layout/activity_launcher.xml",
            "layout/launcher_controls.xml",
            "layout/launcher_disc_cards.xml",
            "layout-land/activity_launcher.xml",
            "mipmap-anydpi-v26/ic_launcher.xml",
            "values/colors.xml",
            "values/dimens.xml",
            "values/strings.xml",
            "values/styles.xml",
            "values-v28/styles.xml",
            "values-v31/styles.xml",
        )
        for rel in expected_xml:
            path = ANDROID_DIR / "res" / rel
            self.assertTrue(path.is_file(), f"Missing {path}")
            ET.parse(path)

        for btn in (
            "btn_primary.xml",
            "btn_secondary.xml",
            "btn_pill.xml",
            "btn_pill_selected.xml",
        ):
            xml = (ANDROID_DIR / "res/drawable" / btn).read_text(encoding="utf-8")
            self.assertIn("<ripple", xml)
            self.assertIn("<selector", xml)
            self.assertIn("state_focused", xml)

        dimens = (ANDROID_DIR / "res/values/dimens.xml").read_text(encoding="utf-8")
        for match in re.finditer(r'name="(touch_target_[^"]+)">(\d+)dp<', dimens):
            self.assertGreaterEqual(int(match.group(2)), 48, match.group(1))
        for match in re.finditer(r'name="(text_[^"]+)">(\d+(?:\.\d+)?)sp<', dimens):
            self.assertGreaterEqual(float(match.group(2)), 12.0, match.group(1))

        controls_xml = (ANDROID_DIR / "res/layout/launcher_controls.xml").read_text(
            encoding="utf-8"
        )
        for token in (
            "@drawable/splash_emblem",
            "@+id/btn_launch",
            "@+id/btn_renderer_vulkan",
            "@+id/btn_renderer_opengles",
            "@+id/btn_renderer_auto",
            "@+id/btn_renderer_software",
        ):
            self.assertIn(token, controls_xml)

        for layout in (
            "layout/activity_launcher.xml",
            "layout-land/activity_launcher.xml",
        ):
            text = (ANDROID_DIR / "res" / layout).read_text(encoding="utf-8")
            self.assertIn('<include layout="@layout/launcher_controls" />', text)
            self.assertIn('<include layout="@layout/launcher_disc_cards" />', text)

        strings = (ANDROID_DIR / "res/values/strings.xml").read_text(encoding="utf-8")
        self.assertIn("Play Breath of Fire III", strings)
        self.assertIn("NO VULKAN · GLES / SOFTWARE FALLBACK", strings)
        self.assertIn('name="renderer_opengles"', strings)
        self.assertIn('name="hint_opengles"', strings)
        self.assertIn(".cue+.bin · .iso · .bfs · .zip", strings)
        self.assertIn("falls back to OpenGL ES or software when unavailable", strings)

        v31 = (ANDROID_DIR / "res/values-v31/styles.xml").read_text(encoding="utf-8")
        self.assertIn("android:windowSplashScreenBackground", v31)
        self.assertIn("#FF0D1118", v31)

    def test_build_without_disc_index(self) -> None:
        source = (ANDROID_DIR / "build.py").read_text(encoding="utf-8")
        self.assertNotIn("DiscIndex", source)
        self.assertNotIn("generate_index", source)

    def test_thin_java_surface_and_removed_legacy_files(self) -> None:
        for obsolete in (
            "Disc.java",
            "LauncherTheme.java",
            "SafDiscSource.java",
            "tests/DiscTest.java",
        ):
            self.assertFalse((ANDROID_DIR / obsolete).exists(), obsolete)

        java_files = sorted(ANDROID_DIR.glob("*.java"))
        self.assertEqual(
            [p.name for p in java_files],
            ["Game.java", "Launcher.java", "NativeDisc.java", "SafPicker.java"],
        )
        total_lines = sum(
            len(p.read_text(encoding="utf-8").splitlines()) for p in java_files
        )
        self.assertLessEqual(
            total_lines, 650, f"Unexpected Java bloat: {total_lines} lines"
        )

        for path in java_files:
            content = path.read_text(encoding="utf-8")
            self.assertNotIn("reqGlEsVersion", content, path.name)

        game = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        self.assertIn("extends SDLActivity", game)
        self.assertIn("NativeDisc.primaryPath", game)
        self.assertIn("NativeDisc.sanitizeRenderer", game)
        self.assertIn('"--fullscreen"', game)
        self.assertIn('"--renderer="', game)

        native = (ANDROID_DIR / "NativeDisc.java").read_text(encoding="utf-8")
        self.assertIn('System.loadLibrary("SDL3")', native)
        self.assertIn('System.loadLibrary("bof3-classic")', native)

        saf = (ANDROID_DIR / "SafPicker.java").read_text(encoding="utf-8")
        self.assertIn("MIME_TYPE_DIR", saf)
        self.assertIn("detachFd()", saf)
        self.assertIn("NativeDisc.importFds", saf)

        launcher = (ANDROID_DIR / "Launcher.java").read_text(encoding="utf-8")
        self.assertIn("setContentView(R.layout.activity_launcher)", launcher)
        self.assertIn("SharedPreferences", launcher)
        self.assertIn("FEATURE_VULKAN_HARDWARE_VERSION", launcher)
        self.assertIn("NativeDisc.defaultRenderer", launcher)
        self.assertIn("ACTION_OPEN_DOCUMENT_TREE", launcher)
        self.assertIn("ACTION_OPEN_DOCUMENT", launcher)
        self.assertIn("ActivityNotFoundException", launcher)

    def test_android_cmake_enables_sdl_opengles(self) -> None:
        cmake = (ANDROID_DIR.parent / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('set(SDL_OPENGLES ON CACHE BOOL "" FORCE)', cmake)
        self.assertIn(
            "target_link_options(SDL3-shared PRIVATE -Wl,-z,max-page-size=16384)", cmake
        )
        self.assertNotIn("../decomp/cmake/native.cmake", cmake)

        app_cmake = (ANDROID_DIR.parent / "src/app/classic/CMakeLists.txt").read_text(
            encoding="utf-8"
        )
        self.assertIn(
            "target_link_options(bof3-classic PRIVATE -Wl,-z,max-page-size=16384)",
            app_cmake,
        )

        launcher = (ANDROID_DIR / "Launcher.java").read_text(encoding="utf-8")
        self.assertIn('"opengles"', launcher)
        self.assertIn("R.id.btn_renderer_opengles", launcher)
        self.assertIn("R.string.hint_opengles", launcher)

    def test_jni_descriptors_match_native_disc_java(self) -> None:
        java = (ANDROID_DIR / "NativeDisc.java").read_text(encoding="utf-8")
        bridge = (
            ANDROID_DIR.parent / "src/platform/android/jni_disc_bridge.cpp"
        ).read_text(encoding="utf-8")

        status_cls, expected = _extract_native_disc_descriptors(java)
        self.assertIn(f'FindClass("{status_cls}")', bridge)
        self.assertEqual(_extract_jni_bridge_descriptors(bridge), expected)

    def test_cli_help_succeeds(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(ANDROID_DIR / "build.py"), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn("--edition", proc.stdout)
        self.assertIn("--check-java", proc.stdout)


class AndroidPackagingTest(unittest.TestCase):
    def test_android_version_order(self) -> None:
        code = android_build.version_code
        project = "0.5.1"
        self.assertEqual(code(project, "4122a42b8e90"), code(project, "0.5.1-dev"))
        ordered = [
            5,  # Previous manifest code.
            code("0.5.0", "0.5.0"),
            code(project, "0.5.1-dev"),
            code(project, "0.5.1-rc.0"),
            code(project, "0.5.1-rc.2"),
            code(project, "0.5.1-rc.10"),
            code(project, "0.5.1-rc.96"),
            code(project, project),
            code("0.5.999", "0.5.999"),
            code("0.6.0", "0.6.0-dev"),
            code("0.999.999", "0.999.999"),
            code("1.0.0", "1.0.0-dev"),
        ]
        self.assertEqual(ordered, sorted(set(ordered)))
        for invalid in ("0.5.1000", "0.1000.0", "21.0.0"):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                code(invalid, invalid)
        for invalid in ("0.5.1-rc.97", "0.5.2"):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                code(project, invalid)

    def test_check_java_dispatches_without_build_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "sdk"
            sdk.mkdir()
            platform_jar = sdk / "android.jar"
            with (
                mock.patch.dict(os.environ, {"ANDROID_HOME": str(sdk)}, clear=False),
                mock.patch.object(
                    android_build, "find_build_tools", return_value=sdk / "tools"
                ) as m_tools,
                mock.patch.object(
                    android_build, "find_platform_jar", return_value=(platform_jar, 35)
                ) as m_plat,
                mock.patch.object(android_build, "run") as run,
            ):
                android_build.main(["--check-java"])
            m_tools.assert_called_once_with(sdk)
            m_plat.assert_called_once_with(sdk)
            commands = [call.args for call in run.call_args_list]
            (link,) = (args for args in commands if args[1] == "link")
            (javac,) = (args for args in commands if args[0] == "javac")
            (dex,) = (args for args in commands if args[0] == sdk / "tools/d8")
            self.assertLess(commands.index(javac), commands.index(dex))
            self.assertLess(commands.index(link), commands.index(javac))
            self.assertIn("--java", link)
            self.assertEqual(link[link.index("--version-name") + 1], "0.0.0-dev")
            self.assertEqual(link[link.index("--version-code") + 1], "1")


if __name__ == "__main__":
    unittest.main()
