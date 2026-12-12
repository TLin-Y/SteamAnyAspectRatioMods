import re
import unittest

from export_store_repo import PY_PACKAGES
from support.sandbox import PLUGIN_ROOT


class PackageFilesTests(unittest.TestCase):
    def test_every_runtime_module_is_packaged(self) -> None:
        script = (PLUGIN_ROOT / "scripts" / "package-smoke.ps1").read_text(encoding="utf-8-sig")
        packaged = {path.replace("\\", "/") for path in re.findall(r'"(\w+\\\w+\.py)"', script)}
        modules = {
            path.relative_to(PLUGIN_ROOT).as_posix()
            for package in PY_PACKAGES
            for path in (PLUGIN_ROOT / package).rglob("*.py")
        }
        self.assertEqual(modules, packaged)
