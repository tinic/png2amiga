"""Small analytical checks for the native crop comparison."""
import unittest

import numpy as np

from detail_fixture import fixture, region_contrast, region_errors
from details import metrics, native


def gray(rows):
    return np.repeat(np.array(rows, dtype=np.uint8)[:, :, None], 3, axis=2)


class DetailTests(unittest.TestCase):
    def test_digit_coverage_and_quarter_pixel_phase(self):
        rgb = fixture()
        self.assertEqual(rgb.shape, (144, 224, 3))
        # Top row of zero, then the space before one. Row 12 shifts
        # the same 32-level stroke a quarter pixel to the right.
        self.assertEqual(rgb[0, :4, 1].tolist(), [56, 56, 56, 24])
        self.assertEqual(rgb[12, :4, 1].tolist(), [81, 81, 81, 57])
        self.assertEqual(rgb[96, :4, 1].tolist(), [14, 14, 14, 6])

    def test_fixture_regions_exclude_crossings(self):
        rgb = fixture()
        self.assertTrue(all(v == 0 for v in region_errors(rgb).values()))
        # Add four levels on one complete dark horizontal line. There
        # are two vertical steps per column, plus no horizontal error.
        rgb[103, :112] += 4
        result = region_errors(rgb)
        pairs = 4 * (2 * 112 + 3 * 111)
        self.assertEqual(result.pop("dark_horizontal"), round(4 * 2 * 112 / pairs, 5))
        self.assertTrue(all(v == 0 for v in result.values()))
        with self.assertRaises(ValueError):
            region_errors(rgb[:-1])

    def test_missing_and_reversed_dark_strokes(self):
        rgb = fixture()
        # Four lines with 112 pixels and two edges each. Give the
        # displayed strokes contrasts of 0, -8, 8 and 8 respectively.
        for y, contrast in zip(range(103, 144, 12), (0, -8, 8, 8)):
            rgb[y - 1:y + 2, :112] = 16
            rgb[y, :112] = 16 + contrast
        r = region_contrast(rgb)
        self.assertEqual(r["dark_horizontal"]["pairs"], 896)
        self.assertEqual(r["dark_horizontal"]["decoded"], 2)
        self.assertEqual(r["dark_horizontal"]["flat_fraction"], 0.25)
        self.assertEqual(r["dark_horizontal"]["reversed_fraction"], 0.25)
        self.assertEqual(r["dark_horizontal"]["correct_fraction"], 0.5)
        self.assertEqual(r["dark_checker"]["flat_fraction"], 0)
        self.assertEqual(r["dark_checker"]["correct_fraction"], 1)
        self.assertEqual(r["dark_checker"]["source"], r["dark_checker"]["decoded"])

    def test_four_level_stroke_threshold(self):
        # Horizontal quarter phases mix an eight-level checker into
        # steps of zero, four and eight. Inverting keeps every sign negative.
        r = region_contrast(255 - fixture())["dark_checker"]
        self.assertEqual(r["pairs"], 1664)
        self.assertEqual(r["reversed_fraction"], 1)
        self.assertEqual(r["correct_fraction"], 0)
        self.assertEqual(r["decoded"], -r["source"])

    def test_contrast_loss_and_excess(self):
        # Both edge directions, including a falling edge exactly at threshold.
        ref = gray([[0, 40, 20]])
        m = metrics(ref, gray([[0, 35, 5]]))
        self.assertEqual(m["edges"], 2)
        self.assertEqual(m["loss"], 2.5)
        self.assertEqual(m["excess"], 5)
        self.assertEqual(m["edge_mae"], 7.5)
        self.assertIsNone(m["dark_mae"])

    def test_reversed_vertical_edge(self):
        m = metrics(gray([[0], [80]]), gray([[80], [0]]))
        self.assertEqual(m["loss"], 160)
        self.assertEqual(m["excess"], 0)
        self.assertIsNone(m["edge_return"])

    def test_individual_strong_steps(self):
        # Two 20-level steps and a weak step. The average error falls,
        # but the falling step crosses the target by one level.
        ref = gray([[0, 20, 0, 10]])
        old = gray([[0, 30, 5, 15]])
        new = gray([[0, 20, 1, 30]])
        for axis in (0, 1):
            a, b, c = (x.swapaxes(axis, 0) for x in (ref, old, new))
            key = "strong_steps_outside_interval"
            self.assertIsNone(metrics(a, b)[key])
            self.assertEqual(metrics(a, b, b)[key], 0)
            self.assertEqual(metrics(a, a, b)[key], 0)
            self.assertEqual(metrics(a, c, b)[key], 1)
            self.assertEqual(metrics(a, b, a)[key], 2)
        with self.assertRaises(ValueError):
            metrics(ref, new, old[:, :-1])

    def test_both_sides_of_a_step(self):
        # The central edge is exact. After subtracting the source slopes
        # there is a four-level return on the left and two on the right.
        ref = gray([[12, 10, 30, 32]])
        out = gray([[16, 10, 30, 30]])
        for a, b in [(ref, out), (ref[:, ::-1], out[:, ::-1]),
                     (ref.transpose(1, 0, 2), out.transpose(1, 0, 2))]:
            m = metrics(a, b)
            self.assertEqual(m["edge_mae"], 0)
            self.assertEqual(m["adjacent_pairs"], 2)
            self.assertEqual(m["adjacent_mae"], 3)
            self.assertEqual(m["edge_return"], 3)

    def test_continuing_slope_is_not_a_return(self):
        m = metrics(gray([[7, 10, 30, 30]]), gray([[17, 10, 30, 34]]))
        self.assertEqual(m["adjacent_pairs"], 1)
        self.assertEqual(m["adjacent_mae"], 4)
        self.assertEqual(m["edge_return"], 0)

    def test_patch_boundaries(self):
        ref = gray([[0, 1, 2, 3, 4]] * 5)
        out = ref.copy()
        out[:, 4] += 3
        out[4] += 7
        out[1, 1] = 255  # Interior step, away from both seams.
        self.assertEqual(metrics(ref, out)["seam_mae"], 5)
        self.assertEqual(metrics(ref[:4], out[:4])["seam_mae"], 3)
        self.assertIsNone(metrics(ref[:4, :4], out[:4, :4])["seam_mae"])

    def test_equal_channel_sums_different_luma(self):
        ref = np.array([[[100, 0, 0], [0, 100, 0]]], dtype=np.uint8)
        self.assertEqual(metrics(ref, ref)["edge_mae"], 0)
        self.assertEqual(metrics(ref, gray([[40, 40]]))["loss"], 50.26)

    def test_dark_mask_and_empty_edges(self):
        m = metrics(gray([[30, 31, 32]]), gray([[30, 30, 38]]))
        self.assertEqual(m["dark_pairs"], 1)
        self.assertEqual(m["dark_mae"], 1)
        self.assertEqual(m["gradient_mae"], 4)
        self.assertIsNone(m["edge_mae"])
        self.assertIsNone(m["block_mae"])

    def test_block_brightness_and_incomplete_border(self):
        ref = gray([[100] * 17] * 9)
        out = ref.copy()
        # Equal and opposite error within one block cancels. The second
        # block is 16 levels brighter. Ignore the incomplete row and column.
        out[:8, :4] = 0
        out[:8, 4:8] = 200
        out[:8, 8:16] = 116
        out[8] = out[:, 16] = 255
        self.assertEqual(metrics(ref, out)["block_mae"], 8)

    def test_aligned_tone_separates_checker_and_tile_bias(self):
        ref = gray([[100] * 9] * 5)
        out = ref.copy()
        out[:4, :2] = 80
        out[:4, 2:4] = 120
        out[:4, 4:8:2] = 110
        out[:4, 5:8:2] = 90
        out[4] = out[:, 8] = 255
        m = metrics(ref, out)
        self.assertEqual(m["tone2"], 10)
        self.assertEqual(m["tone4"], 0)
        self.assertIsNone(m["block_mae"])
        self.assertIsNone(metrics(ref[:1], out[:1])["tone2"])

    def test_rgb_error_is_per_channel_and_signed_before_subtraction(self):
        ref = gray([[0, 255]])
        out = ref.copy()
        out[0, 0, 0] = 255
        out[0, 1, 2] = 0
        self.assertEqual(metrics(ref, out)["rgb_mae"], 85)

    def test_noninteger_aspect(self):
        ref = gray([[0, 1], [2, 3], [4, 5]])
        preview = ref[[0, 0, 1, 1, 2]].repeat(2, axis=1)
        np.testing.assert_array_equal(native(preview, 3, 2), ref)
        preview[1, 0] = 9
        with self.assertRaises(ValueError):
            native(preview, 3, 2)
        with self.assertRaises(ValueError):
            native(ref, 4, 2)


if __name__ == "__main__":
    unittest.main()
