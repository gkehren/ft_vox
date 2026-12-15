#!/usr/bin/env python3
"""Regression tests for the analyzer contact-sheet packer (issue #348 review §9.1).

Phase B/F/H appended map layers (`provinces`, `geography`, `geology`,
`materials`, `features`) to the seven Phase A maps, so a packed sheet must cope
with 7 to 12 layers without ever painting a map under the metrics panel. The
geometry lives in `contact_sheet_layout`, which these tests pin; a pixel-level
check then proves the packing actually follows it and that a v3-era directory
still produces the historical seven-layer layout.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import worldgen_analyzer as wa  # noqa: E402

EXTRA_LAYERS = [
    ("provinces.png", (40, 90, 140)),
    ("geography.png", (70, 120, 60)),
    ("geology.png", (150, 90, 40)),
    ("materials.png", (120, 60, 130)),
    ("features.png", (60, 140, 150)),
]
BASE_LAYERS = [
    "height.png",
    "shaded_relief.png",
    "continentality.png",
    "climate.png",
    "biome.png",
    "relief_profile.png",
    "drainage.png",
]


def _solid_png(path: Path, size: tuple[int, int], rgb: tuple[int, int, int]) -> None:
    width, height = size
    wa.write_rgb_png(path, width, height, bytearray(bytes(rgb) * (width * height)))


def _rect_overlap(a: tuple[int, int, int, int], b: tuple[int, int, int, int]) -> bool:
    ax, ay, aw, ah = a
    bx, by, bw, bh = b
    return ax < bx + bw and bx < ax + aw and ay < by + bh and by < ay + ah


class ContactSheetLayoutTests(unittest.TestCase):
    TILE = (64, 224)

    def layout(self, n_panels: int, **kwargs) -> dict:
        return wa.contact_sheet_layout(n_panels, *self.TILE, **kwargs)

    def test_every_layer_count_keeps_a_free_cell_for_the_metrics_panel(self) -> None:
        for n in range(7, 13):
            with self.subTest(layers=n):
                layout = self.layout(n, has_report=True)
                self.assertIsNotNone(layout["metrics"])
                self.assertNotIn(layout["metrics"], layout["cells"])
                self.assertEqual(len(layout["cells"]), n)

    def test_cells_never_overlap_and_stay_inside_the_sheet(self) -> None:
        tile_w, tile_h = self.TILE
        for n in range(1, 13):
            with self.subTest(layers=n):
                layout = self.layout(n, has_title=True, has_report=True)
                rects = [(x, y, tile_w, tile_h + layout["label_h"]) for x, y in layout["cells"]]
                for i, rect in enumerate(rects):
                    self.assertGreaterEqual(rect[0], 0)
                    self.assertGreaterEqual(rect[1], layout["header_h"])
                    self.assertLessEqual(rect[0] + rect[2], layout["sheet_w"])
                    self.assertLessEqual(rect[1] + rect[3], layout["sheet_h"])
                    for other in rects[i + 1 :]:
                        self.assertFalse(_rect_overlap(rect, other), (n, rect, other))

    def test_metrics_panel_does_not_overlap_any_map(self) -> None:
        tile_w, tile_h = self.TILE
        for n in range(7, 13):
            with self.subTest(layers=n):
                layout = self.layout(n, has_report=True)
                panel = (
                    layout["metrics"][0],
                    layout["metrics"][1],
                    tile_w,
                    tile_h + layout["label_h"],
                )
                for rect in [(x, y, tile_w, tile_h + layout["label_h"]) for x, y in layout["cells"]]:
                    self.assertFalse(_rect_overlap(panel, rect), (n, panel, rect))
                clip = layout["metrics_clip"]
                self.assertLessEqual(clip[0] + clip[2], layout["sheet_w"])
                self.assertLessEqual(clip[1] + clip[3], layout["sheet_h"])

    def test_metrics_panel_is_in_the_second_row(self) -> None:
        layout = self.layout(9, has_report=True)
        self.assertEqual(layout["metrics"][1], layout["cells"][layout["cols"]][1])

    def test_tile_too_short_for_the_metrics_panel_is_a_hard_error(self) -> None:
        with self.assertRaises(ValueError):
            wa.contact_sheet_layout(7, 64, 64, has_report=True)
        # Without a report there is nothing to paint, so a short tile is fine.
        wa.contact_sheet_layout(7, 64, 64, has_report=False)

    def test_no_layers_is_an_error(self) -> None:
        with self.assertRaises(ValueError):
            wa.contact_sheet_layout(0, 64, 224)

    def test_historical_seven_layer_geometry_is_unchanged(self) -> None:
        layout = self.layout(7, has_title=False, has_report=True)
        self.assertEqual(layout["cols"], 4)
        self.assertEqual(layout["rows"], 2)
        self.assertEqual(layout["pad"], 12)
        self.assertEqual(layout["label_h"], 18)
        self.assertEqual(layout["header_h"], 8)
        self.assertEqual(
            layout["sheet_w"], 12 + 4 * (64 + 12)
        )
        self.assertEqual(
            layout["sheet_h"], 8 + 2 * (224 + 18 + 12) + 12
        )


class ContactSheetPackingTests(unittest.TestCase):
    TILE = (24, 224)

    def _make_window(
        self, root: Path, extra_layers: int, with_report: bool = True
    ) -> list[tuple[str, tuple[int, int, int]]]:
        window = root / "windows" / "regional_s1337_origin"
        window.mkdir(parents=True)
        colours: list[tuple[str, tuple[int, int, int]]] = []
        for idx, name in enumerate(BASE_LAYERS + [f[0] for f in EXTRA_LAYERS[:extra_layers]]):
            colour = (10 + idx * 7, 40 + idx * 3, 90 + idx * 5)
            _solid_png(window / name, self.TILE, colour)
            colours.append((name, colour))
        if with_report:
            (window / "report.json").write_text(
                json.dumps(
                    {
                        "generator_version": 11,
                        "window": {
                            "seed": 1337,
                            "preset": "regional",
                            "step_blocks": 8,
                            "center_x": 0,
                            "center_z": 0,
                        },
                        "fragmentation": {
                            "terrestrial_components_per_km2": 101.1,
                            "terrestrial_single_sample_fraction": 0.5,
                            "terrestrial_boundary_transition_rate": 0.2,
                        },
                        "relief": {
                            "height_land": {"p50": 80.0, "p99": 140.0},
                            "slope_max_delta": {"p95": 1.25},
                        },
                        "hydrology": {
                            "rasterized_water": {
                                "land_pct": 100.0,
                                "ocean_pct": 0.0,
                                "river_pct": 3.0,
                                "elevated_water_pct": 2.0,
                            },
                            "drainage_graph_exact": {
                                "active_flow_saturation": {
                                    "defined": True,
                                    "saturation_pct": 0.5,
                                },
                                "active_chains": 12,
                                "chain_length_blocks": {"max": 2988.0},
                                "chain_reaching_ocean_pct": 93.6,
                            },
                        },
                    }
                ),
                encoding="utf-8",
            )
        return colours, window

    def test_packs_seven_to_twelve_layers_without_overwriting_a_map(self) -> None:
        for extra in range(0, len(EXTRA_LAYERS) + 1):
            with self.subTest(extra_layers=extra), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                colours, window = self._make_window(root, extra)
                n = len(colours)
                out = root / "sheet.png"
                wa.pack_contact_sheet(window, out, title="PHASE J / #348")

                layout = wa.contact_sheet_layout(
                    n, *self.TILE, has_title=True, has_report=True
                )
                width, height, pixels = wa.read_rgb_png(out)
                self.assertEqual((width, height), (layout["sheet_w"], layout["sheet_h"]))

                for idx, (name, colour) in enumerate(colours):
                    ox, oy = layout["cells"][idx]
                    for dy in range(self.TILE[1]):
                        off = ((oy + layout["label_h"] + dy) * width + ox) * 3
                        self.assertEqual(
                            tuple(pixels[off : off + 3]),
                            colour,
                            f"layer {name} is not intact at row {dy}",
                        )

    def test_metrics_panel_paints_only_inside_its_cell(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            colours, window = self._make_window(root, len(EXTRA_LAYERS))
            out = root / "sheet.png"
            wa.pack_contact_sheet(window, out)
            layout = wa.contact_sheet_layout(
                len(colours), *self.TILE, has_title=False, has_report=True
            )
            width, height, pixels = wa.read_rgb_png(out)
            mx, my = layout["metrics"]
            clip = layout["metrics_clip"]
            background = (22, 26, 32)

            def pixel(x: int, y: int) -> tuple[int, int, int]:
                off = (y * width + x) * 3
                return tuple(pixels[off : off + 3])

            # Outside the clip rectangle the cell is untouched background.
            for x in range(mx, mx + self.TILE[0]):
                self.assertEqual(pixel(x, clip[1] + clip[3] - 1), background)
            # The heading and at least one metric line are actually drawn.
            drawn = sum(
                1
                for y in range(my, my + layout["label_h"] + 60)
                for x in range(mx, mx + self.TILE[0])
                if pixel(x, y) != background
            )
            self.assertGreater(drawn, 0)

    def test_historical_directory_without_report_keeps_the_original_layout(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            colours, window = self._make_window(root, 0, with_report=False)
            out = root / "sheet.png"
            wa.pack_contact_sheet(window, out)
            layout = wa.contact_sheet_layout(
                len(colours), *self.TILE, has_title=False, has_report=False
            )
            self.assertIsNone(layout["metrics"])
            width, height, _ = wa.read_rgb_png(out)
            self.assertEqual((width, height), (layout["sheet_w"], layout["sheet_h"]))

    def test_missing_layer_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _, window = self._make_window(root, 0, with_report=False)
            (window / "biome.png").unlink()
            with self.assertRaises(FileNotFoundError):
                wa.pack_contact_sheet(window, root / "sheet.png")


if __name__ == "__main__":
    unittest.main(verbosity=2)
