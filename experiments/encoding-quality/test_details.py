"""Small analytical checks for the native crop comparison."""
import unittest

import numpy as np

from details import metrics, native


def gray(rows):
    return np.repeat(np.array(rows, dtype=np.uint8)[:, :, None], 3, axis=2)


class DetailTests(unittest.TestCase):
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
