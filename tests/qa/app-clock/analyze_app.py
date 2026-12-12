"""Compare only verified, private Niconeon receipts against the pinned synthetic inputs."""
import argparse
import json
from pathlib import Path

from analyze_clock import RATE, clock, content, link_packets, offline, require
from inspect_app_sequence import inspect, read_packets, receipt
from verify_job import APP, verify

PINS = {
    'clean': '3297a5e5df19fdc5708cec73532ff1dd64b29623cdcac3f249c5475156ce30d1',
    'fault': '72250de5dea9324533f569750aba1fe6059a64e36b4173f9b9be4e3ae766631d',
}


def media(path, pid):
    """Additional coverage from the same property events, through the last marker."""
    rows = [line.split('\t') for line in path.read_text().splitlines()]
    require(rows and all(int(p) == pid for p, ms, ao in rows), 'foreign or missing media events')
    times = [int(ms) for _, ms, ao in rows if ao == 'wasapi']
    after = [(int(ms), ao) for _, ms, ao in rows if 8000 <= int(ms) <= 11500]
    complete = bool(after and after[0][0] <= 8100 and after[-1][0] >= 10863 and
                    all(ao == 'wasapi' for _, ao in after) and
                    all(0 < b[0] - a[0] <= 500 for a, b in zip(after, after[1:])))
    return dict(wasapi_events=len(times), first_ms=min(times, default=None), last_ms=max(times, default=None),
                late_events=len(after), late_coverage=complete)


def application(root, kind, control):
    launch = receipt(root / 'launch.json')
    job = receipt(root / 'job-events-summary.json')
    require(verify(root, APP) in ('direct', 'direct_plus_system_console'), 'unknown private process tree')
    require(launch['observer_pid'] == job['observer_pid'] and launch['watchdog'] is False and
            launch['exit_code'] == 0 and launch['fixture_sha256'].lower() == PINS[kind] and
            launch['private_ini_count'] >= 1 and launch['private_db_count'] == 0,
            'launch, input hash or isolation mismatch')
    legacy = inspect(kind, root)
    cap = legacy['capture']
    require(legacy['verified_private_process_tree'] and cap['rate'] == RATE and
            not (root / 'render-clock.json').exists(), 'invalid app clock or private tree')
    require('file-loaded-selected-audio-track=1' in (root / 'audio-init.log').read_text().splitlines(),
            'synthetic audio track not selected')
    timeline = media(root / 'playback.log', cap['pid'])
    signal = content(root, kind, control)
    packets = link_packets(read_packets(root / 'packets.csv'), signal)
    virtual = clock(receipt(root / 'capture-clock.json'), 'virtual_capture', job['observer_pid'], signal['frames'])
    require(not virtual['overflow'] and virtual['transfer_covered'], 'incomplete capture clock log')
    require(legacy['numbered_content_matches_fixture'] == signal['sequence_matches_expected'] and
            legacy['device_position'] == packets['numbered_device_position'], 'inconsistent receipts')
    exact = bool(signal['sequence_matches_expected'] and signal['matches_clean'] == (kind == 'clean')
                 and signal['payload_lengths'] == [180, 180] and legacy['wasapi_receipts_in_media_window'])
    return dict(stimulus=kind, identified=exact, legacy=legacy, media=timeline,
                signal=signal, packets=packets, virtual_capture=virtual,
                render_clock='not_observed_in_app', physical_output='not_measured')


def compare(root):
    digital = root / 'digital'
    offline(digital)  # The same detector must identify both controls before comparing them.
    arms = {k: application(root / k, k, receipt(digital / k / 'anchors.json')) for k in PINS}
    identified = all(a['identified'] for a in arms.values())
    alignment = all(a['signal']['markers_identical_both_channels'] for a in arms.values())
    packet_qpc = all(a['packets']['numbered_qpc'] and all(t['qpc'] for t in a['packets']['marker_trains'])
                     for a in arms.values())
    # Preserve the existing clean-arm gate exactly in legacy; neither a functioning
    # QPC nor identification of the fault substitutes for an independent clock.
    return dict(app=arms, pair_identified=identified, marker_spacing_exact=alignment,
                qpc_intervals_checked=packet_qpc, late_wasapi_covered=all(a['media']['late_coverage']
                                                                        for a in arms.values()),
                strict_audio_continuity_gate=False, physical_output='not_measured',
                scope='signal identification experiment only; strict per-arm results in app.*.legacy')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--live', action='store_true')
    args = parser.parse_args()
    if args.live:
        report = compare(args.root)
        (args.root / 'app-results.json').write_text(json.dumps(report, indent=2, allow_nan=False) + '\n',
                                                     encoding='utf8')
        for kind, arm in report['app'].items():
            print(kind, 'identified', arm['identified'], 'capture clock', arm['virtual_capture']['state'],
                  'device', arm['legacy']['device_position'], 'legacy strict',
                  arm['legacy']['strict_audio_continuity_gate'])
        print('Paired content only:', report['pair_identified'], 'marker spacing:', report['marker_spacing_exact'],
              'No physical-output qualification.')
        if not report['pair_identified']:
            raise SystemExit(3)
    else:
        offline(args.root / 'digital')
        print('Nine digital controls verified, no live evidence claimed.')
