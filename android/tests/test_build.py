"""Unit tests for Android SDK/NDK discovery, resources, and packaging in android/build.py."""

from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

ANDROID_DIR = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("android_build", ANDROID_DIR / "build.py")
assert SPEC is not None and SPEC.loader is not None
android_build = importlib.util.module_from_spec(SPEC)
sys.modules["android_build"] = android_build
SPEC.loader.exec_module(android_build)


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
            (sdk / "build-tools" / "99.0.0").mkdir(parents=True)  # incomplete dir ignored
            self.assertEqual(android_build.find_build_tools(sdk), sdk / "build-tools/36.1.0")

            for api in (34, 35, 36):
                jar = sdk / "platforms" / f"android-{api}" / "android.jar"
                jar.parent.mkdir(parents=True)
                jar.write_bytes(b"")
            (sdk / "platforms/android-99").mkdir(parents=True)  # missing android.jar ignored
            self.assertEqual(
                android_build.find_platform_jar(sdk),
                (sdk / "platforms/android-36/android.jar", 36),
            )

    def test_manifest_is_classic_with_optional_gpu_features_and_splash(self) -> None:
        manifest = (ANDROID_DIR / "AndroidManifest.xml").read_text(encoding="utf-8")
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
        self.assertNotIn("glEsVersion", manifest)
        self.assertNotIn("EDITION", manifest)

    def test_splash_and_icon_resources_are_valid_xml(self) -> None:
        expected = (
            "drawable/ic_launcher_bg.xml",
            "drawable/ic_launcher_fg.xml",
            "drawable/ic_launcher_monochrome.xml",
            "drawable/splash_screen.xml",
            "mipmap-anydpi-v26/ic_launcher.xml",
            "values/styles.xml",
            "values-v28/styles.xml",
            "values-v31/styles.xml",
        )
        for rel in expected:
            path = ANDROID_DIR / "res" / rel
            self.assertTrue(path.is_file(), f"Missing {path}")
            ET.parse(path)

        for rel in (
            "drawable-xxxhdpi/ic_launcher_fg_art.png",
            "drawable-xxxhdpi/splash_emblem.png",
            "drawable-xhdpi/tv_banner.png",
            "mipmap-mdpi/ic_launcher.png",
            "mipmap-hdpi/ic_launcher.png",
            "mipmap-xhdpi/ic_launcher.png",
            "mipmap-xxhdpi/ic_launcher.png",
            "mipmap-xxxhdpi/ic_launcher.png",
            "mipmap-mdpi/ic_launcher_round.png",
            "mipmap-hdpi/ic_launcher_round.png",
            "mipmap-xhdpi/ic_launcher_round.png",
            "mipmap-xxhdpi/ic_launcher_round.png",
            "mipmap-xxxhdpi/ic_launcher_round.png",
        ):
            self.assertTrue((ANDROID_DIR / "res" / rel).is_file(), rel)

        adaptive = (ANDROID_DIR / "res/mipmap-anydpi-v26/ic_launcher.xml").read_text(
            encoding="utf-8"
        )
        self.assertIn("@drawable/ic_launcher_fg_art", adaptive)
        self.assertIn("<monochrome", adaptive)
        self.assertIn("@drawable/ic_launcher_monochrome", adaptive)

        v31 = (ANDROID_DIR / "res/values-v31/styles.xml").read_text(encoding="utf-8")
        self.assertIn("android:windowSplashScreenBackground", v31)
        self.assertIn("#FF0D1118", v31)

        splash = (ANDROID_DIR / "res/drawable/splash_screen.xml").read_text(encoding="utf-8")
        self.assertIn("<layer-list", splash)
        self.assertIn("#FF0D1118", splash)
        self.assertIn("@drawable/splash_emblem", splash)

    def test_game_activity_is_minimal_sdl_bridge(self) -> None:
        game_java = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        self.assertIn("extends SDLActivity", game_java)
        self.assertIn('"SDL3"', game_java)
        self.assertIn('"bof3-classic"', game_java)
        self.assertIn('"--fullscreen"', game_java)
        self.assertIn('"--renderer="', game_java)
        self.assertIn("Disc.primaryDisc", game_java)
        self.assertNotIn("Disc.cue", game_java)
        self.assertNotIn("PackInstaller", game_java)
        self.assertNotIn("AssetManager", game_java)
        self.assertFalse((ANDROID_DIR / "PackInstaller.java").exists())

    def test_launcher_supports_saf_gpu_probe_and_renderer_pref(self) -> None:
        launcher = (ANDROID_DIR / "Launcher.java").read_text(encoding="utf-8")
        game = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        theme = (ANDROID_DIR / "LauncherTheme.java").read_text(encoding="utf-8")
        self.assertIn("SharedPreferences", launcher)
        self.assertIn("FEATURE_VULKAN_HARDWARE_VERSION", launcher)
        self.assertIn("defaultRendererMode", launcher)
        self.assertIn('{"vulkan", "auto", "software"}', launcher)
        self.assertIn('{"Vulkan", "Auto", "Software"}', launcher)
        self.assertIn("READY", launcher)
        self.assertIn("NO VULKAN · SOFTWARE FALLBACK", launcher)
        self.assertNotIn("reqGlEsVersion", launcher)
        self.assertNotIn("opengles", launcher.lower())
        self.assertNotIn("OpenGL ES", launcher)
        self.assertNotIn("opengles", game.lower())
        self.assertIn("ACTION_OPEN_DOCUMENT_TREE", launcher)
        self.assertIn("ACTION_OPEN_DOCUMENT", launcher)
        self.assertIn("FLAG_GRANT_READ_URI_PERMISSION", launcher)
        self.assertIn("ActivityNotFoundException", launcher)
        self.assertIn("splash_emblem", launcher)
        self.assertIn(".cue+.bin · .iso · .bfs · .zip", launcher)
        self.assertIn("Play Breath of Fire III", launcher)
        self.assertIn("Game.EXTRA_RENDERER", launcher)
        self.assertIn("RippleDrawable", theme)

        saf = (ANDROID_DIR / "SafDiscSource.java").read_text(encoding="utf-8")
        self.assertIn("MIME_TYPE_DIR", saf)
        self.assertIn("scanTree", saf)
        self.assertIn("installUniversal", saf)

        disc = (ANDROID_DIR / "Disc.java").read_text(encoding="utf-8")
        self.assertIn("ZipInputStream", disc)
        self.assertIn("primaryDisc", disc)
        self.assertIn("defaultRendererMode", disc)
        self.assertNotIn("opengles", disc.lower())
        self.assertNotIn("formatGlEsVersion", disc)
        self.assertNotIn("static File cue(", disc)

    def test_cli_help_succeeds(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(ANDROID_DIR / "build.py"), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn("--edition", proc.stdout)


if __name__ == "__main__":
    unittest.main()
