"""Exercise the actual parser with digital controls and artificial (not Windows) receipts."""
import csv
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

from analyze_app import PINS, compare
from test_verify_job import VerifyJob as _Example
from inspect_app_sequence import receipt


def write(path, rows):
    with path.open('w', newline='', encoding='ascii') as f:
        out = csv.DictWriter(f, fieldnames=list(rows[0]))
        out.writeheader()
        out.writerows(rows)


def fixture(base, original):
    job = _Example()
    job.setUp()
    shutil.copytree(original, base / 'digital')
    for kind in PINS:
        root = base / kind
        shutil.copytree(original / kind, root)
        frames = receipt(root / 'anchors.json')['frames']
        assert frames == 576000
        write(root / 'job-events.csv', job.rows)
        write(root / 'packets.csv', [dict(ordinal=i, frames=480, flags=0, device_frame=0,
                                          qpc_100ns=100+100000*(i//480)) for i in range(0, frames, 480)])
        (root / 'audio-init.log').write_text('file-loaded-selected-audio-track=1\n')
        (root / 'playback.log').write_text(''.join(f'11\t{i}\twasapi\n' for i in range(0,12000,100)))
        for file, payload in {
            'job-events-summary': job.job,
            'capture': dict(pid=11, rate=48000, capture_completed=True, exit_code=0, active_processes=0,
                            total_processes=2, mode='PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE'),
            'launch': dict(observer_pid=10, watchdog=False, exit_code=0, fixture_sha256=PINS[kind],
                           private_ini_count=1, private_db_count=0),
            'capture-clock': dict(pid=10, role='virtual_capture', service_hr=-2147467262, frequency_hr=-1,
                                  frequency=0, overflow=False, samples=[dict(hr=-2147467262, drained=frames,
                                                                          position=0, qpc_100ns=0)])
        }.items():
            (root / (file + '.json')).write_text(json.dumps(payload))


class AppPair(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        fixture(self.root, ORIGINAL)

    def test_e_nointerface_no_position(self):
        result = compare(self.root)
        self.assertTrue(result['pair_identified'] and result['marker_spacing_exact'] and
                        result['qpc_intervals_checked'] and result['late_wasapi_covered'])
        for kind, arm in result['app'].items():
            self.assertEqual(arm['virtual_capture']['state'], 'unavailable')
            self.assertEqual(arm['legacy']['device_position'], 'all_zero')
            self.assertFalse(arm['legacy']['strict_audio_continuity_gate'])
            self.assertEqual(arm['signal']['matches_clean'], kind == 'clean')

    def test_clean_replayed_instead_of_fault(self):
        shutil.copyfile(self.root/'clean/numbered-signal.json', self.root/'fault/numbered-signal.json')
        self.assertFalse(compare(self.root)['pair_identified'])

    def test_one_wrong_channel(self):
        file = self.root/'fault/numbered-signal.json'
        record = receipt(file)
        record['channels'][1]['slots'][1] = -1
        file.write_text(json.dumps(record))
        self.assertFalse(compare(self.root)['pair_identified'])

    def test_wrong_fixture_or_job(self):
        path = self.root/'clean/launch.json'
        original = receipt(path)
        for change in (dict(fixture_sha256=PINS['fault']), dict(observer_pid=11), dict(watchdog=True),
                       dict(private_ini_count=0), dict(private_db_count=1)):
            path.write_text(json.dumps(dict(original, **change)))
            with self.assertRaises(ValueError):
                compare(self.root)

    def test_late_audio_and_marker_clock_are_independent(self):
        path = self.root/'clean/playback.log'
        path.write_text(''.join(path.read_text().splitlines(keepends=True)[:60]))
        with (self.root/'fault/packets.csv').open(newline='') as file:
            rows = list(csv.DictReader(file))
        rows[900]['flags'] = 4
        write(self.root/'fault/packets.csv', rows)
        result = compare(self.root)
        self.assertTrue(result['pair_identified'])
        self.assertFalse(result['late_wasapi_covered'] or result['qpc_intervals_checked'])


if __name__ == '__main__':
    ORIGINAL = Path(sys.argv.pop(1))
    unittest.main(defaultTest='AppPair')
