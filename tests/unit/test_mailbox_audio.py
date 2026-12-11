import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts" / "release"))
from summarize_mailbox_audio import summarize


class MailboxAudioTest(unittest.TestCase):
    def setUp(self):
        self.pid, self.frequency, self.digest = 43, 1000, "f" * 64
        self.clock = {"source": "mpv_async_requests", "qpc_frequency": self.frequency, "process_id": self.pid,
                      "overflow": False, "samples": [[t, t + 1, t - 10000] for t in range(10000, 41100, 25)]}
        self.playback = {"success": True, "mode": "mixed400-fixed", "audio_clock": self.clock}
        self.launch = {"child_pid": self.pid, "process_exit": 0, "audio_requested": True,
                       "isolated_profile_cleaned": True, "isolated_ini_observed": True, "isolated_store_observed": True,
                       "executable_sha256": self.digest, "fixture_sha256": self.digest}
        self.meter = {"child_pid": self.pid, "endpoint_role": "default_render_multimedia",
                      "qpc_frequency": self.frequency, "nominal_sample_ms": 50, "child_exited": True, "schema": 1,
                      "executable_sha256": self.digest, "samples": [
                          {"qpc": t + 2, "read_start_qpc": t - 2, "peak": 0 if 17000 <= t <= 17100 else .125}
                          for t in range(10000, 42000, 50)]}

    def result(self):
        return summarize(self.playback, self.launch, self.meter, .001)

    def test_brackets_readings_and_measures_low_streak_without_estimates(self):
        result = self.result()
        self.assertTrue(result["qualified_feed_coverage"])
        self.assertTrue(result["valid_entry_to_feed"])
        self.assertEqual(result["below_floor_runs_at_least_two_samples"], 1)
        self.assertEqual(result["longest_below_floor_observed_qpc_span_ms"], 100)

    def test_clock_gap_at_entry_is_not_complete_coverage(self):
        self.clock["samples"] = [sample for sample in self.clock["samples"] if not 10975 <= sample[0] <= 11375]
        result = self.result()
        self.assertFalse(result["valid_entry_to_feed"])
        self.assertFalse(result["qualified_feed_coverage"])

    def test_missing_meter_breaks_streak_and_foreign_pid_fails(self):
        self.meter["samples"][141]["peak"] = None
        result = self.result()
        self.assertFalse(result["qualified_feed_coverage"])
        self.assertEqual(result["missing_meter_samples_in_feed"], 1)
        self.assertEqual(result["below_floor_runs_at_least_two_samples"], 0)
        self.meter["child_pid"] = self.pid + 1
        with self.assertRaises(ValueError):
            self.result()


if __name__ == "__main__":
    unittest.main()
