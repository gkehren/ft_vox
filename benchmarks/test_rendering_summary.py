"""Standard-library tests for the document generator."""
import tempfile
import unittest
from pathlib import Path

import rendering_summary as summary


class SummaryTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.doc = Path(tmp.name) / "report.md"
        self.text = "before\r\n<!-- rendering:a -->\r\nold\r\n<!-- /rendering:a -->\r\nafter"
        self.doc.write_bytes(self.text.encode())

    def test_only_generated_content_changes(self):
        with self.assertRaisesRegex(ValueError, "drifted"):
            summary.sync_doc(self.doc, {"a": "new"})
        summary.sync_doc(self.doc, {"a": "new"}, True)
        self.assertEqual(self.doc.read_bytes().decode(), self.text.replace("old", "new"))
        summary.sync_doc(self.doc, {"a": "new"})

    def test_bad_markers_leave_file_intact(self):
        for text in (self.text + self.text, self.text.replace("<!-- rendering:a -->", ""),
                     "<!-- /rendering:a --><!-- rendering:a -->"):
            self.doc.write_bytes(text.encode())
            with self.assertRaisesRegex(ValueError, "marker"):
                summary.sync_doc(self.doc, {"a": "ignored"}, True)
            self.assertEqual(self.doc.read_bytes().decode(), text)
        self.doc.write_bytes(self.text.encode())
        with self.assertRaisesRegex(ValueError, "marker"):
            summary.sync_doc(self.doc, {"a": "new", "missing": "x"}, True)
        self.assertEqual(self.doc.read_bytes().decode(), self.text)

    def test_historical_overview(self):
        c = summary.check.load(summary.RESULTS / "rendering-v2-1440.csv")
        self.assertIn("Low | 0.991 | 1.739 | 4.212 | mountains 5.391 | 600.3", summary.overview([c]))
        self.assertIn("water_shallow_top | 1.578", summary.detail(c))

    def test_official_controls(self):
        controls = summary.official(summary.RESULTS / "reference")
        self.assertEqual(len(controls), 3)
        self.assertIn("3440×1440 | Cinematic | 2.104 | 2.527 | 2.555 | water_shore 3.170",
                      summary.overview(controls))
        self.assertIn("1920 | Low | 0.245 | 0.292 | 0.051 | 0.057 | 0.049 | off | 0.096",
                      summary.pass_costs(controls))

    def test_final1080_source_mapping(self):
        c = summary.check.load(summary.RESULTS / "rendering-v2-1080.csv")
        summary.check_sources(c, summary.RESULTS)
        c.meta["sources"]["forest"]["scene"] = "meadow"
        with self.assertRaisesRegex(ValueError, "invalid final1080 source mapping for forest"):
            summary.check_sources(c, summary.RESULTS)

    def test_spread(self):
        self.assertEqual(summary.spread([3, 5, 1], 4)[3:], [3, 1, 5, "133.33", 4, "within"])
        self.assertEqual(summary.spread([0, 0, 2], .05)[6:], ["n/a", .05, "review"])
        self.assertEqual(summary.spread([0, 0, 0], .05)[6:], ["0", .05, "within"])


if __name__ == "__main__":
    unittest.main()
