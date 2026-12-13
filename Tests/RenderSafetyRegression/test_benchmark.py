"""No graphics processes or real child processes in this suite."""
from pathlib import Path
import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Scripts"))
import BenchmarkNightStation as bench


class BenchmarkTests(unittest.TestCase):
    def test_default_refuses_gpu_and_cook(self):
        with patch.object(bench, "execute") as run, contextlib.redirect_stderr(io.StringIO()):
            for args in ([], ["--cook-only"], ["--allow-gpu", "--fps", "31"],
                         ["--allow-gpu", "--runs", "4"]):
                with patch.object(sys, "argv", ["test", "--cli", "cli", "--player", "player", *args]):
                    with self.assertRaises(SystemExit):
                        bench.main()
            run.assert_not_called()

    def test_failure_blocks_restart(self):
        with tempfile.TemporaryDirectory() as folder:
            marker = Path(folder) / "run.guard"
            bench.guarded_session(lambda: None, marker)
            self.assertFalse(marker.exists())
            with self.assertRaises(TimeoutError):
                bench.guarded_session(lambda: self.timeout(), marker)
            self.assertTrue(marker.exists())
            with self.assertRaises(SystemExit):
                bench.guarded_session(lambda: self.fail("restarted"), marker)

    def timeout(self):
        child = MagicMock()
        child.poll.return_value = None
        with patch.object(bench.subprocess, "Popen") as process, patch.object(
                bench.time, "monotonic", side_effect=[0,61]):
            process.return_value.__enter__.return_value = child
            try:
                bench.guarded_run(["never-launched"], metrics=MagicMock(is_file=lambda: False), timeout=240)
            finally:
                child.terminate.assert_called_once()

    def test_nonzero_exit(self):
        with patch.object(bench.subprocess, "Popen") as process:
            child = process.return_value.__enter__.return_value
            child.poll.return_value = child.returncode = 6
            with self.assertRaises(subprocess.CalledProcessError):
                bench.guarded_run(["never-launched"], timeout=120)
            child.terminate.assert_not_called()

    def test_truncated_capture(self):
        with tempfile.TemporaryDirectory() as folder:
            result = Path(folder) / "frames.csv"
            result.write_text("Frame,CpuMs\n1,3\n")
            with self.assertRaises(ValueError):
                bench.summarize(result)

    def test_device_and_validation_log(self):
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / "player.log"
            for backend, prefix in [("opengl", "Renderer"), ("vulkan", "Vulkan device")]:
                log.write_text(f"TomCat: {prefix}: Test GPU 1\n")
                with contextlib.redirect_stdout(io.StringIO()):
                    bench.verify_device(log, backend, "Test GPU")
                with self.assertRaises(RuntimeError):
                    bench.verify_device(log, backend, "Test GPU 2")
                log.write_text(log.read_text() + "Vulkan validation ERROR: invalid access\n")
                with self.assertRaises(RuntimeError):
                    bench.verify_device(log, backend, "Test GPU")

    def test_invalid_warmup_cannot_launch(self):
        with patch.object(bench, "execute") as run, contextlib.redirect_stderr(io.StringIO()):
            for frames, warmup in [(4,0), (12,8), (2000,0), (50,-1)]:
                args = ["test", "--cli", "cli", "--player", "player", "--allow-gpu",
                        "--frames", str(frames), "--warmup", str(warmup)]
                with patch.object(sys, "argv", args), self.assertRaises(SystemExit):
                    bench.main()
            run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
