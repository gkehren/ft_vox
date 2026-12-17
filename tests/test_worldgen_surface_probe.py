import unittest

from worldgen_surface_probe import proposal


class SurfaceTests(unittest.TestCase):
    def test_lip_varies_but_flat_cliff_and_shore_are_untouched(self):
        flat = (75, 6, 0)
        def heights(other):
            return {proposal(42, x, -8, flat, [flat] * 3 + [other])[0] for x in range(-80, 80)}
        self.assertEqual(heights((74, 6, 0)), {74, 75})
        for protected in (flat, (70, 6, 0), (74, 6, 76), (76, 6, 0)):
            self.assertEqual(heights(protected), {75})

    def test_exposure_and_material_proxy(self):
        for biome in (1, 5, 12, 17):
            flat = (82, biome, 0)
            rock = (84, biome, 0)
            a = proposal(42, -16, 0, flat, [flat] * 4)
            b = proposal(42, -16, 0, flat, [rock] + [flat] * 3)
            self.assertTrue(0 < a[1] < b[1] <= 1)
            self.assertEqual(b, proposal(42, -16, 0, flat, [flat] * 3 + [rock]))


if __name__ == "__main__":
    unittest.main()
