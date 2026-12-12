import unittest

from check import cases, compare, read


def fake(worker=False, miss=False):
    lines = []
    for tag, frames in cases():
        for ms in frames:
            missing = worker and ((tag.startswith('held') and ms < 60) or (tag.startswith('free') and miss and ms == 0))
            got = 0 if missing else 2
            mask = 3 if got and ms < 60 else 0
            digest = ('a' if mask else 'b') * 64
            lines.append(f'INK_GL {tag} {ms} {got} {mask} {digest} 1 2 3 4 1')
    return '\n'.join(lines+['42 passed, 0 failed, 0 skipped'])


class ParserTest(unittest.TestCase):
    def test_equivalence(self):
        self.assertTrue(compare(read(fake()), read(fake(True)))['first_frame_equivalent_in_sample'])

    def test_no_late_credit(self):
        result = compare(read(fake()), read(fake(True, True)))
        self.assertFalse(result['first_frame_equivalent_in_sample'])
        groups = result['simulated_media_only']
        self.assertEqual(groups['first_0_retry_0']['late_only'], 16)
        self.assertEqual(groups['first_0_retry_1']['recovery'], 16)
        self.assertEqual(groups['first_0_retry_1']['worker_first'], 0)

    def test_bad_packet(self):
        x = fake(True)
        for bad in (x.replace('a'*64, 'f'*64, 1), x+x, x.split('\n', 1)[1], x.replace('2 3 ', '2 0 ', 1),
                    x.replace('held-0-0-0 0 0 0', 'held-0-0-0 0 2 3'), x.replace('0 skipped', '1 skipped')):
            with self.assertRaises(ValueError):
                compare(read(fake()), read(bad))


if __name__ == '__main__':
    unittest.main()
