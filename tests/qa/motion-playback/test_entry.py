"""Replay identical wall timelines with different time-pos sampling phase."""
from copy import deepcopy
import unittest

from entry import entry


def case(next_poll, draw):
    cached = 1100 if draw >= next_poll else 1000
    return {
        "entry_overflow": False, "feed_start_ms": 1000, "first_draw_media_ms": cached,
        "entry_gui": [
            ["poll", 900000, 900, 0], ["poll", 1000000, 1000, 0],
            ["trigger", 1000000, 1000, 0], ["append_begin", 1005000, 4609, 0],
            ["append_end", 1015000, 4609, 0], ["tick", 1080000, 80, 0],
            ["local", 1080100, 4609, 0], ["moved", 1081500, 0, 0],
            ["crossed", 1081501, 0, 0], ["poll", next_poll, 1100, 0],
        ],
        "entry_render": [["draw", draw, cached, 5], ["first_id", draw, 0, 5], ["swap", draw+500, cached, 5]]
    }


class ClockTest(unittest.TestCase):
    def test_delayed_poll_does_not_delay_draw(self):
        a = entry(case(1102000, 1098000))
        b = entry(case(1096000, 1098000))
        self.assertEqual(b["cached_media_ms"] - a["cached_media_ms"], 100)
        self.assertEqual(a["trigger_to_draw_us"], b["trigger_to_draw_us"])
        self.assertEqual(a["target_to_draw_est_us"], b["target_to_draw_est_us"])

    def test_real_delay_survives_equal_cached_positions(self):
        a = entry(case(1100000, 1084000))
        b = entry(case(1100000, 1099000))
        self.assertEqual(a["cached_media_ms"], b["cached_media_ms"])
        self.assertEqual(b["trigger_to_draw_us"] - a["trigger_to_draw_us"], 15000)

    def test_late_admission_keeps_original_target(self):
        a = case(1100000, 1099000)
        b = deepcopy(a)
        for event in b["entry_gui"][1:] + b["entry_render"]:
            event[1] += 40000
            if event[0] in ("poll", "trigger", "draw", "swap"):
                event[2] += 40
        b["first_draw_media_ms"] += 40
        self.assertEqual(entry(a)["trigger_to_draw_us"],entry(b)["trigger_to_draw_us"])
        self.assertEqual(entry(b)["target_to_draw_est_us"] - entry(a)["target_to_draw_est_us"], 40000)

    def test_corrupt_swap(self):
        b = case(1100000, 1099000)
        b["entry_render"][-1][-1] += 1
        with self.assertRaises(ValueError):
            entry(b)


if __name__ == "__main__":
    unittest.main()
