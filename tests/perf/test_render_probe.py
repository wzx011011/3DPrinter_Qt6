import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts/perf"))
import run_benchmark_dashboard as dashboard

FRAME = "[FRAME-STATS] frames 900 p50_ms 1.2 p95_ms 2.4 max_ms 4 render_ms_sum 800.5 elapsed_ms 1001"
SWAP = "[SWAP-STATS] frames {} elapsed_ms {} p50_ms 16.2 p95_ms 18.5 max_ms 24.1"


class RenderProbeTests(unittest.TestCase):
    def probe(self, *lines, timeout=False, ready=True):
        before = dict(os.environ)
        with tempfile.TemporaryDirectory() as directory, patch.object(sys, "platform", "darwin"), \
                patch.object(subprocess, "Popen") as launch:
            models = Path(directory)
            (models / "bench_sphere_5m.stl").touch()
            proc = launch.return_value.__enter__.return_value
            proc.returncode = 0
            if ready:
                lines = ("[FRAME-MODEL-READY]", *lines)
            proc.communicate.return_value = ("\n".join(lines), None)
            if timeout:
                proc.communicate.side_effect = [subprocess.TimeoutExpired("gui", 10),
                                                subprocess.TimeoutExpired("gui", 5),
                                                proc.communicate.return_value]
            alias = models
            if os.name == "posix":
                alias = models / "alias"
                alias.symlink_to(models, target_is_directory=True)
            with patch.object(dashboard, "BUILD_DIR", alias), \
                    patch.object(dashboard, "_sample_rss_mib", return_value=123):
                result = dashboard.run_render_probe(models / "gui", models)
            if timeout:
                proc.terminate.assert_called_once()
                proc.kill.assert_called_once()
                self.assertEqual(result["sphere_5m_rss_mib"], 123)
            env = launch.call_args.kwargs["env"]
            self.assertEqual(Path(env["HOME"]).parent, models.resolve())
            self.assertEqual(env["HOME"], env["CFFIXED_USER_HOME"])
            self.assertEqual(env["HOME"], env["OWZX_ISOLATED_HOME"])
            self.assertNotEqual(env["HOME"], before.get("HOME"))
            self.assertFalse(Path(env["HOME"]).exists())
            self.assertEqual(dict(os.environ), before)
            return result

    def test_independent_warmups_and_weighted_rate(self):
        result = self.probe(FRAME.replace("1.2", "99"), SWAP.format(1, 1000), FRAME,
                            SWAP.format(40, 800.5), SWAP.format(80, 1202.5))
        self.assertEqual(result["sphere_5m_orbit_fps"], 59.9)
        self.assertEqual(result["sphere_5m_swap_p95_ms"], 18.5)
        self.assertEqual(result["sphere_5m_swap_max_ms"], 24.1)
        self.assertEqual(result["sphere_5m_frame_p50_ms"], 1.2)
        self.assertEqual(result["intervals"][1]["render_ms_sum"], 800.5)
        old = {"render_probe": {"sphere_5m_orbit_fps": 900}}
        rows = dashboard.dashboard_metrics({"render_probe": result}, old)
        self.assertIsNone(next(row for row in rows if row["current_text"] == "59.9 FPS")["baseline"])

    def test_empty_window_cannot_produce_orbit_fps(self):
        self.assertIsNone(self.probe(FRAME, SWAP.format(60, 1000), SWAP.format(60, 1000),
                                     ready=False))

    def test_missing_or_invalid_swaps(self):
        self.assertIsNone(self.probe("unrelated"))
        for lines in ([], [SWAP.format(60, 1000), SWAP.format(60, 0), SWAP.format(60, "1.2.3")]):
            result = self.probe(FRAME, FRAME, *lines)
            self.assertIsNone(result["sphere_5m_orbit_fps"])
            self.assertNotIn("sphere_5m_swap_p50_ms", result)
            self.assertEqual(result["sphere_5m_frame_max_ms"], 4)

    def test_swaps_without_render_stats(self):
        result = self.probe(SWAP.format(1, 1000), SWAP.format(48, 1000), timeout=True)
        self.assertEqual(result["sphere_5m_orbit_fps"], 48)
        self.assertNotIn("sphere_5m_frame_p95_ms", result)


if __name__ == "__main__":
    unittest.main()
