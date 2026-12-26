"""CPU-only regression tests for rendering campaign readers and budget policy."""
import copy
import csv
import json
import tempfile
import unittest
import zlib
from pathlib import Path

import check_rendering as check
import integration_report as integration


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
                graphics = dict.fromkeys(check.GRAPHICS_BOOL, False)
                graphics.update(dict.fromkeys(check.GRAPHICS_REAL, 1.0))
                graphics.update(dict.fromkeys(check.GRAPHICS_INT, 1))
                graphics.update(shadowMapSize=1024, ssaoEnabled=tier > 0, fxaaEnabled=tier > 0)
                views.append(dict(scene=scene, tier=tier, fixture=scene+"-vox1-123", seed=-42, radius=5,
                                  resident_chunks=121, shadow_chunks=80, opaque_chunks=30,
                                  opaque_draws=100, opaque_indices=600, water_indices=0,
                                  eye=[-10, 100, 0], yaw=0, pitch=30, fov=80, time=11, day=.37,
                                  water_draws=0, distance=[192, 512, 160, 280], fog=[1]*8,
                                  exposure=1.25, underwater=False,
                                  graphics=graphics))
                for metric in metrics:
                    self.rows.append([1920, 1080, scene, tier, 100, metric, 200, 1, 2, 3])
        self.m = dict.fromkeys(set(check.REQUIRED) | check.BUILD_FIELDS, "test")
        self.m.update(engine="abc012345", harness="1234abcd", submission="submitAndWait",
                      present="offscreen", percentile="nearest-rank", schema=2, intervals=1, matrix=2, dirty=False, driver=1, vendor=1, device=1,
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

    def test_depth_prepass_contract(self):
        self.m["intervals"] = 2
        self.write()
        with self.assertRaisesRegex(ValueError, "Depth prepass.*missing interval"):
            check.load(self.csv)
        prepass = [[*r[:5], "Depth prepass", *r[6:]] for r in self.rows if r[5] == "Opaque"]
        self.write(self.rows + prepass)
        self.assertEqual(len(check.load(self.csv).rows), 16 * (16 + 3 * 18))
        self.m["intervals"] = 1
        self.write(self.rows + prepass)
        with self.assertRaisesRegex(ValueError, "unknown or forbidden"):
            check.load(self.csv)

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
        b.meta.update(engine="0123456", harness="cbe54a0", campaign="new")
        self.assertEqual(check.compatible(a, b), [])
        for field, value in [("cpu", "other"), ("compiler", "other"), ("arch", "other"),
                             ("compiler_version", "other"), ("flags", "other"), ("build", "Debug"),
                             ("extent", [3440, 1440]), ("driver", 2), ("pack_crc32", 1),
                             ("generator", 12), ("validation", True), ("tiers", [3, 2, 1, 0])]:
            c = copy.deepcopy(b)
            c.meta[field] = value
            with self.assertRaisesRegex(ValueError, "incompatible " + field):
                check.compatible(a, c, "quality")
        for field in ("seed", "yaw", "exposure", "radius", "fixture", "eye", "resident_chunks"):
            c = copy.deepcopy(b)
            c.meta["views"][0][field] = 999
            with self.assertRaisesRegex(ValueError, "incompatible " + field):
                check.compatible(a, c, "quality")
        b.meta["views"][0]["graphics"]["shadowMapSize"] = 2048
        with self.assertRaisesRegex(ValueError, "quality-reason"):
            check.compatible(a, b)
        self.assertEqual(check.compatible(a, b, "higher resolution"),
                         ["meadow/0/shadowMapSize"])

    def test_workload_semantics(self):
        for field, value in (("radius", -1), ("radius", 0), ("water_draws", -2),
                             ("tier", False), ("tier", 4), ("seed", True), ("eye", [0, 1, float("inf")]),
                             ("pitch", 90), ("fov", 180), ("fov", 0), ("exposure", 0),
                             ("distance", [192, 100, 160, 280]), ("distance", [1, 2, 4, 3]),
                             ("fixture", ""), ("fixture", "wrong-vox1-123"),
                             ("resident_chunks", 0), ("opaque_draws", True),
                             *((field, -1) for field in check.DRAW_FIELDS)):
            with self.subTest(field=field, value=value):
                view = self.m["views"][0]
                old, view[field] = view[field], value
                self.write()
                with self.assertRaisesRegex(ValueError, "invalid " + field):
                    check.load(self.csv)
                view[field] = old

    def test_schema_types(self):
        for field, value, diagnostic in (("schema", True, "manifest schema"),
                                         ("matrix", 2.0, "scene matrix"),
                                         ("intervals", True, "interval schema"),
                                         ("frames_in_flight", 2, "frames_in_flight")):
            with self.subTest(field=field):
                old, self.m[field] = self.m[field], value
                self.write()
                with self.assertRaisesRegex(ValueError, diagnostic):
                    check.load(self.csv)
                self.m[field] = old

    def test_graphics_contract(self):
        graphics = self.m["views"][0]["graphics"]
        for field in ("ssaoEnabled", "fxaaEnabled", "autoExposureEnabled"):
            with self.subTest(field=field):
                graphics[field] = True
                self.write()
                with self.assertRaisesRegex(ValueError, field):
                    check.load(self.csv)
                graphics[field] = False
        del graphics["waterRoughness"]
        self.write()
        with self.assertRaisesRegex(ValueError, "graphics fields changed.*waterRoughness"):
            check.load(self.csv)

    def test_experimental_only(self):
        self.write()
        a = check.load(self.csv)
        for field, value, message in (("engine", "unknown", "invalid engine"),
                                      ("harness", "invalid", "invalid harness"),
                                      ("engine", "0000000", "invalid engine"),
                                      ("cpu", "unknown", "unknown cpu"),
                                      ("dirty", True, "dirty checkout")):
            with self.subTest(field=field):
                b = copy.deepcopy(a)
                b.meta[field] = value
                with self.assertRaisesRegex(ValueError, message + ".*provenance-reason"):
                    check.compatible(a, b)
                if field in check.BUILD_FIELDS:
                    with self.assertWarnsRegex(UserWarning, "local test"):
                        check.provenance(b.meta, "local test")
                else:
                    with self.assertWarnsRegex(UserWarning, "local test"):
                        check.compatible(a, b, provenance_reason="local test")

    def test_culling_difference(self):
        self.write()
        a = check.load(self.csv)
        b = copy.deepcopy(a)
        a.meta["views"][0]["water_draws"] = 10
        b.meta["views"][0]["opaque_draws"] = 90
        with self.assertWarnsRegex(UserWarning, "water_draws changed 10 -> 0") as seen:
            self.assertEqual(check.compatible(a, b), [])
        self.assertTrue(any("opaque_draws changed 100 -> 90" in str(w.message) for w in seen.warnings))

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

    def test_integration_matrix(self):
        self.m.update(build="Release", validation=False, generator=11)
        root = self.csv.parent
        for size, extent in integration.EXTENTS.items():
            for side, revision in (("a", "1234567"), ("i", "abcdeff")):
                for index in range(1, 4):
                    directory = root / f"{size}-{index}-{side}"
                    directory.mkdir()
                    self.csv = directory / "baseline.csv"
                    self.manifest = directory / "baseline_manifest.json"
                    self.m.update(extent=extent, campaign=directory.name, engine=revision, harness=revision)
                    self.m["views"][0]["opaque_draws"] = 120 if size == "3440" else 100
                    rows = copy.deepcopy(self.rows)
                    for row in rows:
                        row[:2] = extent
                        if side == "i" and row[5] == "GPU Frame":
                            row[4] += check.MEMORY + 1
                            row[7:] = ([1, 2, 200] if index == 1 else [1.2, 2, 3])
                        elif side == "i":
                            row[4] += check.MEMORY + 1
                    self.write(rows)
        report = list(integration.compare(root))
        self.assertEqual(len(report), 3 * len(self.rows))
        self.assertEqual(report[0][8:11], (1.2, 2, 3))
        self.assertEqual(report[0][-1], "p50 memory")
        self.assertEqual(report[1][-1], "")
        self.m["campaign"] = "1080-1-a"
        self.manifest.write_text(json.dumps(self.m))
        with self.assertRaisesRegex(ValueError, "duplicate campaign"):
            list(integration.compare(root))

    def test_integration_contract(self):
        self.write()
        a = check.load(self.csv)
        b = copy.deepcopy(a)
        view = b.meta["views"][2]
        view["fog"][3] += 12
        view["shadow_chunks"] += 1
        integration.match(a, b)
        with self.assertRaisesRegex(ValueError, "incompatible fog"):
            check.compatible(a, b)
        for key in ("seed", "fixture", "opaque_indices", "day", "eye", "exposure"):
            with self.subTest(key=key):
                changed = copy.deepcopy(b)
                changed.meta["views"][2][key] = None
                with self.assertRaisesRegex(ValueError, key):
                    integration.match(a, changed)
        for key in ("bloomIntensity", "postContrast", "postSaturation"):
            with self.subTest(key=key):
                changed = copy.deepcopy(b)
                changed.meta["views"][2]["graphics"][key] += 1
                with self.assertRaisesRegex(ValueError, key):
                    integration.match(a, changed)

    def test_memory(self):
        a = check.Campaign({}, {}, {("dry", 0): 1})
        b = check.Campaign({}, {}, {("dry", 0): 1 + 16 * 1024**2})
        self.assertEqual(list(check.flags(a, b)), [])
        b.memory["dry", 0] += 1
        self.assertIn("16 MiB", next(check.flags(a, b)))


if __name__ == "__main__":
    unittest.main()
