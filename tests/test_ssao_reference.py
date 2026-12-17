"""Analytical reference for the shipped ssao.frag.glsl slice normalization."""
import math
import unittest


def shader_side(c_n, s_n, horizon, distance, radius):
    """Single shader horizon contribution, including tangent and falloff."""
    m = math.hypot(c_n, s_n)
    if m < 1e-6:
        return 0.0
    sin_h, cos_h = math.sin(horizon), math.cos(horizon)
    cos_n, sin_n = c_n / m, s_n / m
    if sin_h <= -cos_n:
        return 0.0
    weight = 1.0 - min(max(distance / radius, 0.0), 1.0)
    return m * (1.0 + (sin_h * cos_n - cos_h * sin_n)) * weight


def reference_side(c_n, s_n, horizon, distance, radius):
    """Independent midpoint integral of N·d over the occluded arc."""
    tangent = math.atan2(s_n, c_n) - math.pi / 2
    if horizon <= tangent:
        return 0.0
    n = 2048
    width = (horizon - tangent) / n
    total = sum(c_n * math.cos(angle) + s_n * math.sin(angle)
                for angle in (tangent + (i + 0.5) * width for i in range(n)))
    return total * width * max(0.0, 1.0 - distance / radius)


class SsaoReferenceTest(unittest.TestCase):
    def test_shader_formula_matches_integral(self):
        for theta_deg in (0, 9, 45, 70, 90, 130, 170, 180):
            theta = math.radians(theta_deg)
            for m in (0.25, 0.9, 1.0):
                c_n, s_n = m * math.cos(theta), m * math.sin(theta)
                for h in (-70, -5, 0, 30, 70, 89):
                    for distance in (0.0, 0.7, 1.0, 1.1):
                        angle = math.radians(h)
                        self.assertAlmostEqual(
                            shader_side(c_n, s_n, angle, distance, 1.0),
                            reference_side(c_n, s_n, angle, distance, 1.0),
                            delta=3e-7,
                        )

    def test_combined_bound_and_front_facing_enclosure(self):
        for degrees in range(0, 181, 3):
            theta = math.radians(degrees)
            for m in (0.4, 0.9, 1.0):
                c_n, s_n = m * math.cos(theta), m * math.sin(theta)
                h = math.pi / 2  # limiting horizon on both sides
                positive = shader_side(c_n, s_n, h, 0.0, 1.0)
                negative = shader_side(-c_n, s_n, h, 0.0, 1.0)
                self.assertAlmostEqual(positive + negative, 2 * m)
                self.assertGreaterEqual(1.0 - (positive + negative) / 4.0, 0.5 - 1e-12)

        dirs = 8
        h = math.pi / 2
        enclosed = [shader_side(0.0, 1.0, h, 0.0, 1.0) * 2.0] * dirs
        ao = 1.0 - sum(enclosed) / (4.0 * dirs)
        self.assertAlmostEqual(ao, 0.5)
        self.assertEqual(math.floor(ao * 255 + 0.5), 128)

    def test_tangent_cutoff_and_monotone_weighted_horizon(self):
        self.assertEqual(shader_side(0.0, 1.0, 0.0, 0.0, 1.0), 0.0)
        self.assertEqual(shader_side(0.0, 0.0, 1.0, 0.0, 1.0), 0.0)
        near = shader_side(0.0, 1.0, 0.75, 0.25, 1.0)
        farther = shader_side(0.0, 1.0, 1.25, 0.9, 1.0)
        self.assertGreater(near, farther)
        self.assertEqual(max(near, farther), near)


if __name__ == "__main__":
    unittest.main()
