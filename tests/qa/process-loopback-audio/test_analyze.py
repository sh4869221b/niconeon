import copy
import unittest

from analyze import inspect


def synthetic(kind):
    pid = 77
    rate, bin_frames = 48000, 240
    capture = dict(mode="PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE", pid=pid, total_processes=1,
                   exit_code=0, capture_completed=True, active_processes=0, rate=rate, bin_frames=bin_frames,
                   resume_qpc=100000000, qpc_hz=10000000)
    packets = [dict(ordinal=i*480, frames=480, qpc_100ns=100000000+i*100000, device_frame=500+i*480,
                    flags=2 if kind=="gap" and 600 <= i < 608 else 0) for i in range(1200)]
    bins = []
    for i in range(2400):
        ms = i * 5
        marker = 1000 <= ms < 1200 or 11000 <= ms < 11200
        quiet = kind == "gap" and 6000 <= ms < 6080
        signal = dict(rms=0 if quiet else 0.10, tone_1k=0 if quiet or marker else 0.13,
                      tone_2k=0.13 if marker else 0)
        bins.append(dict(ordinal=i*bin_frames,
                         **{f"{key}_{channel}": value for key, value in signal.items()
                            for channel in ("left", "right")}))
    playback = [(pid, ms, "wasapi") for ms in range(100, 12000, 100)]
    return capture, packets, bins, playback


class Analysis(unittest.TestCase):
    def test_detects_known_short_silence_and_continuity(self):
        self.assertEqual(inspect("continuous", *synthetic("continuous"))["quiet_intervals_ms"], [])
        self.assertEqual(inspect("gap", *synthetic("gap"))["quiet_intervals_ms"], [(6000, 6080)])
        with self.assertRaisesRegex(ValueError, "unplanned quiet interval"):
            inspect("continuous", *synthetic("gap"))
        with self.assertRaisesRegex(ValueError, "positive control missing"):
            inspect("gap", *synthetic("continuous"))

    def test_missing_or_invalid_packets_are_never_silence(self):
        for field, replacement, reason in (("device_frame", 123, "device sample gap"),
                                            ("qpc_100ns", 10, "QPC time"),
                                            ("flags", 4, "timestamp error"),
                                            ("flags", 1, "discontinuity")):
            values = copy.deepcopy(synthetic("gap"))
            values[1][604][field] = replacement
            with self.assertRaisesRegex(ValueError, reason):
                inspect("gap", *values)

    def test_rejects_unrelated_stream_or_incomplete_anchor(self):
        values = synthetic("continuous")
        playback = [(pid, ms, "null") for pid, ms, _ in values[3]]
        with self.assertRaisesRegex(ValueError, "did not corroborate"):
            inspect("continuous", *values[:3], playback)
        with self.assertRaisesRegex(ValueError, "two synthetic"):
            inspect("continuous", *values[:2], values[2][:2000], values[3])
        values[0]["total_processes"] = 2
        with self.assertRaisesRegex(ValueError, "single-process"):
            inspect("continuous", *values)

    def test_rejects_channel_loss_and_missing_backend_observations(self):
        values = synthetic("continuous")
        pid = values[0]["pid"]
        with self.assertRaisesRegex(ValueError, "WASAPI receipts did not cover"):
            inspect("continuous", *values[:3], [(pid, 0, "wasapi"), (pid, 11200, "wasapi")])
        for i in range(6000 // 5, 6080 // 5):
            values[2][i]["rms_left"] = 0
            values[2][i]["tone_1k_left"] = 0
        with self.assertRaisesRegex(ValueError, "active stereo fixture tone missing"):
            inspect("continuous", *values)

    def test_rejects_unreported_device_clock_and_partial_capture(self):
        values = synthetic("gap")
        for packet in values[1]:
            packet["device_frame"] = 0
        with self.assertRaisesRegex(ValueError, "device position unavailable"):
            inspect("gap", *values)
        values[0]["capture_completed"] = False
        with self.assertRaisesRegex(ValueError, "single-process"):
            inspect("gap", *values)


if __name__ == "__main__":
    unittest.main()
