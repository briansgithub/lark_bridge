from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest


MODULE_PATH = Path(__file__).resolve().parents[1] / "build_firmware.py"
SPEC = importlib.util.spec_from_file_location("build_firmware", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
build_firmware = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(build_firmware)


class BuildFirmwareTests(unittest.TestCase):
    def test_output_command_is_pinned(self) -> None:
        lock = build_firmware.load_lock()
        command = build_firmware.docker_command("output", lock, "docker-test", pull=False)
        rendered = " ".join(command)
        self.assertEqual(command[:3], ["docker-test", "run", "--rm"])
        self.assertEqual(command[3:5], ["--pull", "never"])
        self.assertIn("espressif/idf:v6.0.2", command)
        self.assertIn("7101770dc6db2667b3c477cc31365dd1acd6db4e", rendered)
        self.assertIn("set-target esp32", rendered)
        self.assertNotIn("--preview set-target esp32", rendered)

    def test_s31_command_uses_pinned_target(self) -> None:
        lock = build_firmware.load_lock()
        command = build_firmware.docker_command("s31", lock, pull=True)
        rendered = " ".join(command)
        self.assertIn("--pull always", rendered)
        self.assertIn("espressif/idf:v6.1.1", command)
        self.assertIn("051e4c4eb20346e043cdd47bc388fde75ff8af63", rendered)
        self.assertIn("set-target esp32s31", rendered)
        self.assertNotIn("--preview", rendered)

    def test_image_kind_selects_overlay_and_version(self) -> None:
        lock = build_firmware.load_lock()
        release = " ".join(build_firmware.docker_command("s31", lock, pull=False))
        test = " ".join(build_firmware.docker_command("s31", lock, pull=False, image="test"))
        self.assertIn('SDKCONFIG_DEFAULTS="sdkconfig.defaults"', release)
        self.assertIn("LARKBRIDGE_IMAGE_KIND=release", release)
        self.assertIn('SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.test"', test)
        self.assertIn("LARKBRIDGE_IMAGE_KIND=test", test)
        self.assertRegex(test, r"PROJECT_VER=[0-9a-f]{12}(-dirty)?-test")
        with self.assertRaises(ValueError):
            build_firmware.docker_command("s31", lock, pull=False, image="debug")

    def test_lock_schema_is_rejected(self) -> None:
        with self.assertRaises(ValueError):
            build_firmware.target_config({"schema": 1}, "output")


if __name__ == "__main__":
    unittest.main()
