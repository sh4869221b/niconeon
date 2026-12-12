"""Receipt mutations must never authorize unknown or ambiguous private Job members."""

import unittest
from verify_job import APP, REFERENCE, classify
from inspect_app_sequence import clocks, signal
from sequence import DATA, TAIL


class VerifyJob(unittest.TestCase):
    def setUp(self):
        self.job = dict(verified_process_tree=True, direct_pid=11, observer_pid=10,
                        direct_creation_filetime=2, observer_creation_filetime=1, direct_exit_filetime=20,
                        active_when_sampled=0, overflow=0, observer_error=0, total_processes=2,
                        verified_add_identities=2, observed_add_notices=2)
        main = dict(pid=11, event=6, received_qpc=1, creation_filetime=2, exit_filetime=20,
                    verified_parent_pid=10, image=APP, identity="job_handle_verified",
                    expected_path_and_file_id=1, parent_creation_filetime=1)
        child = dict(main, pid=12, creation_filetime=3, exit_filetime=21, verified_parent_pid=11,
                     image='conhost.exe', expected_path_and_file_id=2, parent_creation_filetime=2)
        self.rows = [main, child, dict(pid=11, event=7, received_qpc=2),
                     dict(pid=12, event=7, received_qpc=3), dict(pid=0, event=4, received_qpc=4)]

    def test_verified_direct_only_or_own_console(self):
        self.assertEqual(classify(self.job, self.rows, 11, 2, APP), 'direct_plus_system_console')
        self.assertEqual(classify(self.job, self.rows, 11, 2, REFERENCE), 'unknown')
        for name in (APP, REFERENCE):
            self.assertEqual(classify(dict(self.job, total_processes=1, verified_add_identities=1,
                                           observed_add_notices=1),
                                      [dict(self.rows[0], image=name), self.rows[2], self.rows[4]], 11, 1, name),
                             'direct')

    def test_unverified_or_wrong_handle(self):
        for bad in (dict(expected_path_and_file_id=0), dict(expected_path_and_file_id=1), dict(image="other.exe"),
                    dict(verified_parent_pid=13), dict(verified_parent_pid=""), dict(identity="unavailable_at_observation"),
                    dict(pid=11), dict(creation_filetime=1), dict(creation_filetime=22, exit_filetime=30),
                    dict(exit_filetime=0), dict(parent_creation_filetime=1), dict(received_qpc=0)):
            with self.subTest(bad=bad):
                rows = self.rows.copy()
                rows[1] = dict(rows[1], **bad)
                self.assertEqual(classify(self.job, rows, 11, 2, APP), 'unknown')

    def test_unknown_extra_duplicate_or_missing_event(self):
        for bad in (dict(overflow=1), dict(observer_error=5), dict(active_when_sampled=1), dict(direct_pid=12),
                    dict(direct_creation_filetime=3), dict(direct_exit_filetime=19), dict(verified_process_tree=False)):
            self.assertEqual(classify(dict(self.job, **bad), self.rows, 11, 2, APP), 'unknown')
        for rows in (self.rows[:-1], self.rows + [self.rows[1]], [*self.rows[:3], *self.rows[2::2]],
                     [*self.rows[:3], dict(self.rows[3], event=8), self.rows[4]]):
            self.assertEqual(classify(self.job, rows, 11, 2, APP), 'unknown')
        self.assertEqual(classify(self.job, self.rows, 11, 3, APP), 'unknown')

    def test_missing_device_clock_is_not_a_qpc_substitute(self):
        packets = [dict(ordinal=i*480, frames=480, flags=0, device_frame=0, qpc_100ns=1+i*100000)
                   for i in range(3)]
        self.assertEqual(clocks(packets, (0, 1440))[:2], (True, 'all_zero'))
        packets[2]['qpc_100ns'] += 26000
        self.assertFalse(clocks(packets, (0, 1440))[0])
        channel = dict(origin_frame=48000, pilot_windows=200, slots=list(DATA) + list(TAIL))
        self.assertTrue(signal(list(DATA), [channel, channel])[0])
        for bad in (dict(slots=list(DATA)), dict(slots=[-2]*180+list(TAIL)), dict(origin_frame=0)):
            self.assertFalse(signal(list(DATA), [channel, dict(channel, **bad)])[0])


if __name__ == "__main__":
    unittest.main()
