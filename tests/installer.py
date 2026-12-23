"""Installationslogik mit temporären Dateien, ohne Änderungen am Host."""
from pathlib import Path
import importlib.util
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("installer", Path(__file__).resolve().parents[1] / "install.py")
inst = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inst)

CONFIG = "[all]\nenable_uart=1\ncore_freq=250\n"
CMD = "console=tty1 rootwait"
DEFAULTS = 'EBUSD_OPTS="--device=/dev/ttyS0 --scanconfig"\n'


class Installer(unittest.TestCase):
    def test_change_and_repeat(self):
        for old in ("ttyS0", "ttyAMA0", "serial0"):
            config, defaults = inst.plan(CONFIG, CMD, DEFAULTS.replace("ttyS0", old))
            self.assertTrue(config.endswith("dtoverlay=disable-bt\ndtoverlay=ttyebus-zero-w\n"))
            self.assertEqual(defaults, DEFAULTS.replace("ttyS0", "ttyebus"))
            self.assertEqual((config, defaults), inst.plan(config, CMD, defaults))

    def test_unsafe(self):
        for suffix in ("include pi.conf", "dtoverlay=miniuart-bt", "enable_uart=0",
                       "dtoverlay=uart1", "dtoverlay=disable-bt", "gpio=14-15=a0"):
            with self.subTest(suffix=suffix), self.assertRaises(SystemExit):
                inst.plan(CONFIG + suffix, CMD, DEFAULTS)
        for console in ("console=serial0,115200", "console=ttyAMA0", "earlycon", "console=ttyS0"):
            with self.subTest(console=console), self.assertRaises(SystemExit):
                inst.plan(CONFIG, CMD + " " + console, DEFAULTS)
        for opts in ("", DEFAULTS * 2, DEFAULTS.replace("ttyS0", "ttyUSB0"),
                     DEFAULTS.replace("--scanconfig", "--device=/dev/serial0")):
            with self.assertRaises(SystemExit):
                inst.plan(CONFIG, CMD, opts)

    def test_failure_restores_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            saved = root / "backup"
            saved.mkdir()
            first, second, third = (root / name for name in ("default", "overlay", "config"))
            first.write_bytes(b"old")
            first.chmod(0o600)
            real = inst.replace

            def fail(path, data):
                if path == third:
                    raise OSError("simulierter Fehler")
                real(path, data)

            with patch.object(inst.tempfile, "mkdtemp", return_value=str(saved)), \
                 patch.object(inst, "replace", side_effect=fail), self.assertRaises(OSError):
                inst.apply({first: b"new", second: b"new", third: b"new"})
            self.assertEqual(first.read_bytes(), b"old")
            self.assertEqual(first.stat().st_mode & 0o777, 0o600)
            self.assertFalse(second.exists())
            self.assertEqual((saved / "default").read_bytes(), b"old")


if __name__ == "__main__":
    unittest.main()
