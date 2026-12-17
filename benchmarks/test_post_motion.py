"""Small fixtures for matching and measuring FXAA motion A/B artifacts."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from PIL import Image

from post_motion import analyses


class PostMotionPairs(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.legacy = Path(temp.name) / "legacy"
        self.revised = Path(temp.name) / "revised"
        self.manifest = {"schema": 1, "width": 16, "height": 12, "samples": 3,
                         "exposure": 1.25, "scenes": [{"name": "aa_silhouette"}]}
        for folder, kernel in ((self.legacy, "legacy"), (self.revised, "revised")):
            scene = folder / "aa_silhouette"
            scene.mkdir(parents=True)
            self.manifest_for(folder, kernel)
            for i in range(3):
                Image.new("RGBA", (16, 12), (i, i, 0, 255)).save(scene / f"{i}.png")

    def manifest_for(self, directory, kernel, **updates):
        (directory / "capture.json").write_text(json.dumps(dict(self.manifest, kernel=kernel, **updates)),
                                                encoding="utf-8")

    def test_equal_look_reports_full_frame_and_roi(self):
        self.assertEqual(list(analyses(self.legacy, self.revised)), [
            ("aa_silhouette", "full", 3, "0.000", "0.000", "0.000", "0.000"),
            ("aa_silhouette", "stair_and_foliage", 3, "0.000", "0.000", "0.000", "0.000"),
        ])

    def test_manifest_mismatch_rejected(self):
        self.manifest_for(self.revised, "revised", exposure=2)
        with self.assertRaisesRegex(ValueError, "exposure"):
            list(analyses(self.legacy, self.revised))

    def test_image_shape_mismatch_rejected(self):
        Image.new("RGBA", (15, 12)).save(self.revised / "aa_silhouette" / "1.png")
        with self.assertRaisesRegex(ValueError, "expected an RGBA PNG"):
            list(analyses(self.legacy, self.revised))

    def test_unlabeled_or_reversed_comparison_rejected(self):
        with self.assertRaisesRegex(ValueError, "legacy-kernel directory first"):
            list(analyses(self.revised, self.legacy))


if __name__ == "__main__":
    unittest.main()
