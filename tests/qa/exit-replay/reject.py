"""Corrupt only temporary copies. Never interfere with a measured arm."""
from pathlib import Path
import json
import shutil
import sys
import tempfile
from replay import compare, qualify


def reject(fn, why):
    try:
        fn()
    except ValueError as exc:
        if why not in str(exc):
            raise
        print("rejected:", why)
        return
    raise AssertionError("did not reject " + why)


def test(source):
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        for file in source.glob('40-17-*'):
            shutil.copy(file, tmp)
        full = json.loads((source / "comparison.json").read_text())
        qualify(full)
        csv = tmp / '40-17-defer.csv'
        rows = csv.read_bytes().splitlines(keepends=True)
        csv.write_bytes(b''.join(rows[:-1]))
        reject(lambda: compare(tmp, 40, 17), "missing or duplicated")
        csv.write_bytes(b''.join([rows[0], rows[2], rows[1]] + rows[3:]))
        reject(lambda: compare(tmp, 40, 17), "source, ID, time or order")
        csv.write_bytes(b''.join(rows))
        path = tmp / '40-17-defer.csv.json'
        original = path.read_text()
        for field in ('ordered_instances', 'page_commands', 'pixel_checks', 'peak_pages'):
            probe = json.loads(original)
            if field == 'peak_pages':
                probe[field] = 9
            elif field == 'pixel_checks':
                probe[field][0][4] = '0'*64
            else:
                probe[field] = '0'*64
            path.write_text(json.dumps(probe))
            def verify():
                qualify({**full, '40-17': compare(tmp, 40, 17)})
            reject(verify, {'ordered_instances': 'snapshot geometry/order',
                            'peak_pages': 'atlas budget'}.get(field, 'unequal command stream'))


if __name__ == '__main__':
    test(Path(sys.argv[1]))
