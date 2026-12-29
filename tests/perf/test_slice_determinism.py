import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts/perf"))
from compare_slice_determinism import compare


class SliceDeterminismTests(unittest.TestCase):
    program = """;LAYER_CHANGE
;Z:0.2
;TYPE:Inner wall
G1 X1 E.1
M73 P10 R2
G1 X2 F200
;LAYER_CHANGE
;Z:0.4
G1 X3 E.1
; CONFIG_BLOCK_START
; wall_loops = 2
; CONFIG_BLOCK_END
"""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.a, self.b = (Path(tmp.name) / x for x in ("a", "b"))
        for folder in (self.a, self.b):
            folder.mkdir()
            (folder / "fixed.3mf").write_bytes(b"model")
            (folder / "owzx.json").write_bytes(b"{}")
            (folder / "job.gcode").write_text(self.program)

    def change(self, before, after):
        (self.b / "job.gcode").write_text(self.program.replace(before, after))
        return compare(self.a, self.b)

    def test_comment_and_line_endings(self):
        data = self.program.replace("X1 E.1", "X1 E.1 ; note").replace("\n", "\r\n")
        (self.b / "job.gcode").write_bytes(data.encode())
        self.assertTrue(compare(self.a, self.b)["match"])

    def test_progress_placement_is_separate(self):
        result = self.change("M73 P10 R2\nG1 X2 F200", "G1 X2 F200\nM73 P10 R2")
        self.assertFalse(result["match"])
        self.assertTrue(result["machine_match"])
        self.assertEqual(result["m73_offsets"], [1])
        self.assertIsNone(self.change("P10", "P11")["m73_offsets"])

    def test_feed_and_motion(self):
        result = self.change("F200", "F201")
        self.assertFalse(result["machine_match"])
        self.assertIsNone(result["first_motion_without_feed"])
        self.assertEqual(result["changed_layers"], [1])
        result = self.change("X1 E.1", "X1 E.1001")
        self.assertEqual(result["first_motion_without_feed"]["right"][2:], (1, "Inner wall"))
        self.assertFalse(self.change(";Z:0.4", ";Z:0.5")["match"])

    def test_reject_incomparable_jobs(self):
        with self.assertRaisesRegex(ValueError, "workload"):
            self.change("loops = 2", "loops = 3")
        (self.b / "fixed.3mf").write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "fixed.3mf"):
            compare(self.a, self.b)


if __name__ == "__main__":
    unittest.main()
