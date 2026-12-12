"""Synthetic HR/position mutations. No process capture, endpoint or audio device."""
from copy import deepcopy
import unittest

from analyze_clock import TOTAL, clock, link_packets


class Mutations(unittest.TestCase):
    def setUp(self):
        self.render = dict(pid=31, role='render', frequency=192000, service_hr=0, frequency_hr=0,
                           buffer_frames=480, overflow=False, samples=[
                               dict(sent=min(TOTAL, 480 * (i+1)), padding=480 if i < 1200 else 0,
                                    position=1920 * i, qpc_100ns=100 + i*100000, hr=0)
                               for i in range(1201)])

    def observe(self):
        return clock(self.render, "render", 31, TOTAL)

    def test_position_is_not_frames(self):
        result = self.observe()
        self.assertEqual(result["nominal_brackets"], [[40, 41], [536, 537], [1080, 1081]])
        self.assertEqual(result["first_to_last_ok_ms"], 12000)

    def test_s_false_and_failed_neighbors(self):
        self.render["samples"][40]["hr"] = 1
        self.render["samples"][536]["hr"] = -1
        result = self.observe()
        self.assertEqual(result["s_false"], 1)
        self.assertEqual(result["nominal_brackets"], [None, None, [1080, 1081]])

    def test_bad_frequency_overflow_identity(self):
        original = deepcopy(self.render)
        for key, value in (("frequency", 0), ("frequency_hr", -1), ("service_hr", -1), ("overflow", True)):
            self.render = dict(original, **{key: value})
            self.assertEqual(self.observe()["nominal_brackets"], [None]*3)
        for key, value in (("pid", 32), ("role", "virtual_capture")):
            self.render = dict(original, **{key: value})
            with self.assertRaises(ValueError):
                self.observe()

    def test_repeated_qpc_and_final_sample_error(self):
        self.render["samples"][-1]["hr"] = -1
        result = self.observe()
        self.assertTrue(result["transfer_covered"])
        self.assertFalse(result["all_observations_ok"])
        self.assertEqual(result["first_to_last_ok_ms"], 11990)
        for row in self.render["samples"]:
            row["qpc_100ns"] = 1
        result = self.observe()
        self.assertGreater(result["qpc_anomalies"], 0)
        self.assertNotIn("first_to_last_ok_ms", result)
        self.assertEqual(result["nominal_brackets"], [None]*3)

    def test_position_and_qpc_rollback(self):
        self.render["samples"][520]["position"] = 1
        self.assertEqual(self.observe()["state"], "backwards")
        self.render["samples"][520]["position"] = 520*1920
        self.render["samples"][540]["qpc_100ns"] = 0
        self.assertEqual(self.observe()["nominal_brackets"], [None]*3)

    def test_packet_error_outside_numbered_window(self):
        packets = [dict(ordinal=i*480, frames=480, device_frame=i*480, qpc_100ns=i*100000+1, flags=0)
                   for i in range(1200)]
        signal = dict(frames=TOTAL, numbered_bounds=[57936, 234576],
                      channels=[dict(markers=[dict(ordinal=x) for x in (19200, 257280, 518400)])])
        self.assertTrue(link_packets(packets, signal)["marker_trains"][0]["qpc"])
        packets[1080]["flags"] = 4
        result = link_packets(packets, signal)
        self.assertTrue(result["numbered_qpc"])
        self.assertFalse(result["marker_trains"][0]["qpc"])

    def test_zero_stream_while_render_and_packet_qpc_progress(self):
        self.assertEqual(self.observe()["state"], "progress")
        capture = dict(pid=32, role="virtual_capture", frequency=48000, service_hr=0, frequency_hr=0,
                       overflow=False, samples=[dict(drained=(i+1)*480, hr=0, position=0, qpc_100ns=i*100000+1)
                                                for i in range(5)])
        self.assertEqual(clock(capture, "virtual_capture", 32, 2400)["state"], "all_zero")
        packets = [dict(ordinal=i*480, frames=480, device_frame=0, qpc_100ns=i*100000+1, flags=0)
                   for i in range(5)]
        signal = dict(frames=2400, numbered_bounds=[10, 2000], channels=[dict(markers=[dict(ordinal=960)])])
        result = link_packets(packets, signal)
        self.assertTrue(result["numbered_qpc"])
        self.assertEqual(result["numbered_device_position"], "all_zero")
        self.assertEqual(result["marker_packets"][0][0]["offset"], 0)
        for row in packets:
            row["device_frame"] = row["ordinal"]
        self.assertEqual(link_packets(packets, signal)["numbered_device_position"], "contiguous")
        packets[2]["device_frame"] += 1
        self.assertEqual(link_packets(packets, signal)["numbered_device_position"], "inconsistent")
        packets[2]["flags"] = 4
        self.assertFalse(link_packets(packets, signal)["numbered_qpc"])
        signal["numbered_bounds"] = None
        self.assertEqual(link_packets(packets, signal)["numbered_device_position"], "unobserved")
        with self.assertRaises(ValueError):
            link_packets(packets[1:], signal)


if __name__ == "__main__":
    unittest.main()
