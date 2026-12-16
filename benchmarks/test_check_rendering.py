"""CPU-only regression tests for rendering campaign readers and budget policy."""
import copy
import csv
import json
import tempfile
import unittest
import zlib
from pathlib import Path

import check_rendering as check


class RenderingTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.csv = Path(tmp.name) / "baseline.csv"
        self.manifest = self.csv.with_name("baseline_manifest.json")
        self.rows = []
        views = []
        for scene in check.MATRICES[2]:
            for tier, metrics in check.INTERVALS[1].items():
                views.append(dict(scene=scene, tier=tier, fixture=scene, seed=42, radius=5,
                                  eye=[0, 100, 0], yaw=0, pitch=30, fov=80, time=11, day=.37,
                                  water_draws=0, distance=[192, 512, 160, 280], fog=[1]*8,
                                  exposure=1.25, underwater=False,
                                  graphics=dict(shadowMapSize=1024, autoExposureEnabled=False,
                                                ssaoEnabled=tier > 0, fxaaEnabled=tier > 0)))
                for metric in metrics:
                    self.rows.append([1920, 1080, scene, tier, 100, metric, 200, 1, 2, 3])
        self.m = dict.fromkeys(check.REQUIRED, "test")
        self.m.update(schema=1, intervals=1, matrix=2, dirty=False, driver=1, vendor=1, device=1,
                      format=50, extent=[1920, 1080], validation=False, generator=11, pack_crc32=2,
                      frames_in_flight=1, warmup=30, samples=200, save_images=False, partial=False,
                      tiers=list(range(4)), views=views)

    def write(self, rows=None, header=check.HEADER):
        with self.csv.open("w", newline="") as stream:
            out = csv.writer(stream)
            out.writerow(header)
            out.writerows(self.rows if rows is None else rows)
        # Rebind each mutation so failures exercise the intended contract.
        self.m["csv_crc32"] = zlib.crc32(self.csv.read_bytes())
        self.manifest.write_text(json.dumps(self.m))

    def test_complete(self):
        self.write()
        self.assertEqual(len(check.load(self.csv).rows), 16 * (15 + 3 * 17))

    def test_historical(self):
        for size in (1080, 1440, 3440):
            p = Path(__file__).parent / "results" / f"rendering-v2-{size}.csv"
            old = check.load(p)
            self.assertEqual(len(old.rows), 990)
            with self.assertRaisesRegex(ValueError, "historical provenance"):
                check.compatible(old, old)

    def test_incomplete(self):
        for rows, key in [
            (self.rows[:-1], "sunset_open/3/AA"),
            ([r for r in self.rows if r[2] != "dry"], "dry/0/GPU Frame"),
            ([r for r in self.rows if r[3] != 2], "meadow/2/GPU Frame"),
            ([r for r in self.rows if r[5] != "Uploads"], "meadow/0/Uploads"),
        ]:
            with self.subTest(key=key):
                self.write(rows)
                with self.assertRaisesRegex(ValueError, key + ".*missing interval"):
                    check.load(self.csv)

    def test_invalid_rows(self):
        for col, value, error in [
            (2, "unknown", "unknown scene"), (3, 5, "unknown tier"),
            (5, "Mystery", "unknown or forbidden"), (5, "SSAO", "forbidden"),
            (5, "AA (FXAA)", "forbidden"), (6, 199, "incomplete samples"),
            (7, -1, "invalid percentiles"), (7, "nan", "invalid percentiles"),
            (9, "inf", "invalid percentiles"), (7, 2.5, "invalid percentiles"),
            (8, "oops", "malformed time"), (4, 0, "invalid allocation"),
            (4, 42, "inconsistent allocation"), (0, 2560, "wrong extent"),
        ]:
            with self.subTest(col=col, value=value):
                first = self.rows[0].copy()
                first[col] = value
                self.write([first, *self.rows[1:]])
                with self.assertRaisesRegex(ValueError, error):
                    check.load(self.csv)

    def test_columns_and_duplicates(self):
        self.write(header=check.HEADER[:-1])
        with self.assertRaisesRegex(ValueError, "invalid CSV header"):
            check.load(self.csv)
        self.write([self.rows[0][:-1]])
        with self.assertRaisesRegex(ValueError, "malformed column count"):
            check.load(self.csv)
        self.write(self.rows + self.rows[:1])
        with self.assertRaisesRegex(ValueError, "meadow/0/GPU Frame: duplicate"):
            check.load(self.csv)

    def test_zero(self):
        self.rows[1][-3:] = [0]*3
        self.write()
        check.load(self.csv)
        self.rows[0][-3:] = [0]*3
        self.write()
        with self.assertRaisesRegex(ValueError, "zero GPU Frame"):
            check.load(self.csv)

    def test_manifest(self):
        self.write()
        self.csv.write_bytes(self.csv.read_bytes() + b"\n")
        with self.assertRaisesRegex(ValueError, "fingerprint mismatch"):
            check.load(self.csv)
        for key, reason in [("schema", "manifest schema"), ("intervals", "interval schema"),
                            ("matrix", "scene matrix")]:
            saved = self.m[key]
            self.m[key] = 77
            self.write()
            with self.assertRaisesRegex(ValueError, reason):
                check.load(self.csv)
            self.m[key] = saved
        self.manifest.unlink()
        with self.assertRaisesRegex(ValueError, "missing manifest"):
            check.load(self.csv)

    def test_compatibility(self):
        self.write()
        a = check.load(self.csv)
        b = copy.deepcopy(a)
        b.meta.update(engine="new", harness="other", dirty=True, campaign="new")
        self.assertEqual(check.compatible(a, b), [])
        for field, value in [("extent", [3440, 1440]), ("driver", 2), ("pack_crc32", 1),
                             ("generator", 12), ("validation", True), ("tiers", [3, 2, 1, 0])]:
            c = copy.deepcopy(b)
            c.meta[field] = value
            with self.assertRaisesRegex(ValueError, "incompatible " + field):
                check.compatible(a, c, "quality")
        for field in ("seed", "yaw", "exposure", "radius", "fixture", "eye"):
            c = copy.deepcopy(b)
            c.meta["views"][0][field] = 999
            with self.assertRaisesRegex(ValueError, "incompatible " + field):
                check.compatible(a, c, "quality")
        b.meta["views"][0]["graphics"]["shadowMapSize"] = 2048
        with self.assertRaisesRegex(ValueError, "quality-reason"):
            check.compatible(a, b)
        self.assertEqual(check.compatible(a, b, "higher resolution"),
                         ["meadow/0/shadowMapSize"])

    def test_limits(self):
        for metric, ref, bounds in [
            ("GPU Frame", [10, 20, 40], [11, 23, 50]),
            ("GPU Frame", [.01, .02, .04], [.11, .12, .14]),
            ("Water", [0, .01, .02], [.05, .06, .07]),
        ]:
            key = "sky", 0, metric
            a = check.Campaign({}, {key: ref}, {})
            b = check.Campaign({}, {key: bounds}, {})
            self.assertEqual(list(check.flags(a, b)), [])
            for i, label in enumerate(check.PCTS):
                changed = bounds.copy()
                changed[i] += .001
                b.rows[key] = changed
                self.assertEqual(len(list(check.flags(a, b))), 1)
                self.assertIn(label, next(check.flags(a, b)))

    def test_memory(self):
        a = check.Campaign({}, {}, {("dry", 0): 1})
        b = check.Campaign({}, {}, {("dry", 0): 1 + 16 * 1024**2})
        self.assertEqual(list(check.flags(a, b)), [])
        b.memory["dry", 0] += 1
        self.assertIn("16 MiB", next(check.flags(a, b)))


if __name__ == "__main__":
    unittest.main()
