"""Integration tests against the compiled zig-out/bin/aui binary."""
import json
import os
import subprocess
import tempfile
import unittest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
AUI_BIN = os.path.join(REPO_ROOT, "zig-out", "bin", "aui")


@unittest.skipUnless(os.path.isfile(AUI_BIN), "zig-out/bin/aui not built")
class TestAuiCli(unittest.TestCase):
    def test_help_flag(self):
        proc = subprocess.run([AUI_BIN, "--help"], capture_output=True, text=True, timeout=5)
        self.assertEqual(proc.returncode, 0)
        self.assertIn("--operations", proc.stdout)
        self.assertIn("--headless", proc.stdout)

    def test_operations_json(self):
        proc = subprocess.run([AUI_BIN, "--operations"], capture_output=True, text=True, timeout=5)
        self.assertEqual(proc.returncode, 0)
        ops = json.loads(proc.stdout)
        self.assertIsInstance(ops, list)
        names = {o["name"] for o in ops}
        for required in (
            "registry.list", "mod.list", "mod.write", "mod.reload",
            "service.list", "service.create", "service.start", "service.stop",
            "settings.get", "settings.set", "ui.theme.set_accent",
            "ui.inspect", "ui.click_label", "ui.move", "ui.click", "ui.drag", "ui.scroll", "ui.type", "ui.key",
        ):
            self.assertIn(required, names)

    def test_headless_from_unrelated_cwd(self):
        # Verifies ResolveExePath finds python/mods and creates workspace dirs properly.
        with tempfile.TemporaryDirectory() as ws, tempfile.TemporaryDirectory() as cwd:
            try:
                proc = subprocess.run(
                    [AUI_BIN, ws, "--headless"],
                    cwd=cwd,
                    capture_output=True,
                    text=True,
                    timeout=2,
                )
                out = proc.stdout + proc.stderr
            except subprocess.TimeoutExpired as exc:
                out = (exc.stdout or b"").decode("utf-8", "replace") + (exc.stderr or b"").decode("utf-8", "replace")
            self.assertIn("A-UI headless host running", out)
            self.assertNotIn("No module named 'aui'", out)
            self.assertTrue(os.path.isdir(os.path.join(ws, "mods")))
            self.assertTrue(os.path.isdir(os.path.join(ws, "services")))

    def test_updater_replaces_binary_creates_backup_and_spawns(self):
        updater_bin = os.path.join(REPO_ROOT, "zig-out", "bin", "aui-update")
        if not os.path.isfile(updater_bin):
            self.skipTest("zig-out/bin/aui-update not built")
        with tempfile.TemporaryDirectory() as tmp:
            src = os.path.join(tmp, "src_app")
            dst = os.path.join(tmp, "dst_app")
            marker = os.path.join(tmp, "ran.txt")
            with open(dst, "w") as f:
                f.write("#!/bin/sh\necho old\n")
            os.chmod(dst, 0o755)
            with open(src, "w") as f:
                f.write(f"#!/bin/sh\necho \"$1\" > \"{marker}\"\n")
            os.chmod(src, 0o755)
            proc = subprocess.run(
                [updater_bin, "0", src, dst, "/tmp/ws-test"],
                capture_output=True, text=True, timeout=10,
            )
            self.assertEqual(proc.returncode, 0)
            self.assertTrue(os.path.isfile(dst + ".prev"))
            # Wait briefly for spawned script to write marker
            import time
            for _ in range(20):
                if os.path.isfile(marker):
                    break
                time.sleep(0.05)
            self.assertTrue(os.path.isfile(marker))
            with open(marker) as f:
                self.assertEqual(f.read().strip(), "/tmp/ws-test")


if __name__ == "__main__":
    unittest.main()
