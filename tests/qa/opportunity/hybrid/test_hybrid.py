"""Fail-closed controls for replay. No Qt executable or user inputs."""
from collections import defaultdict
from copy import deepcopy
from pathlib import Path
import sys
import unittest

from hybrid import fixed, ledger, probes, records


def marker(t,name,*v):
    return [t,name,*v]+[0]*(6-len(v))


class HandoffChecks(unittest.TestCase):
    def setUp(self):
        self.log=defaultdict(list)
        for r in [marker(1,'decision',0,1),marker(2,'bakeChoice',1,0,300,1024,1),
                  marker(3,'transfer',1,1,1024),marker(4,'receive',1,1,1,1024,16,16)]:
            self.log[r[1]].append(r)

    def test_normal_sync_with_marker(self):
        self.assertEqual(ledger(self.log,False)['sync'],[1])

    def test_main_without_marker(self):
        self.log.clear()
        self.setUp()
        del self.log['decision'],self.log['transfer']
        self.assertEqual(ledger(self.log,True)['bytes'],1024)

    def test_reject_missing_wrong_extra(self):
        for replacement in ([],[marker(3,'transfer',1,1,1025)],[marker(3,'transfer',2,1,1024)],
                            self.log['transfer']*2):
            with self.subTest(replacement=replacement), self.assertRaisesRegex(ValueError,'batch marker'):
                self.log['transfer']=replacement
                ledger(self.log,False)

    def test_never_guesses_matching_from_grand_total(self):
        self.log['bakeChoice'].append(marker(5,'bakeChoice',2,0,400,4096,1))
        self.log['transfer']=[marker(3,'transfer',1,1,4096),marker(6,'transfer',1,1,1024)]
        self.log['receive'].append(marker(7,'receive',2,2,1,4096,32,32))
        with self.assertRaisesRegex(ValueError,'batch marker'):
            ledger(self.log,False)

    def test_reject_overflow_and_overlapping_reservations(self):
        for ev in ([marker(0,'reserveSlot',8,1,524289)],[marker(0,'reserveSlot',9,1,524288)],
                   [marker(0,'reserveSlot',1,1,524288)]*2):
            with self.subTest(ev=ev),self.assertRaises(ValueError):
                self.log['reserveSlot']=ev
                ledger(self.log,False)


def mutations(path):
    _,device,_=probes(path,True)
    k=path/'fixed-0'
    ref=records(k,'ink-gui-known',device)[0]
    original=records(k,'ink-reuse-known',device)[0]
    width=records(path,'font-direct',device)[0]['passes'][0]['width']
    check=lambda row:fixed(row,ref,'reuse','known',0,width)
    check(original)
    def edit(kind,idx):
        def apply(r): next(e for e in r['events'] if e[1]==kind)[idx]+=1
        return apply
    cases=[lambda r:r['cases'][0]['gl'].pop(),lambda r:r['cases'][0]['gl'].reverse(),
           lambda r:r['cases'][0]['poses'][0].__setitem__(1,0),
           lambda r:r['cases'][0]['lanes'][0].__setitem__(0,'X'),
           lambda r:r['cases'][0].__setitem__('hash',r['blank']),lambda r:r['hashes'].pop(),
           edit('bakeChoice',6),edit('receive',5),edit('transfer',4),edit('decision',4),
           edit('specBake',6),edit('reserveSlot',4),edit('built',4)]
    for index,mutate in enumerate(cases):
        row=deepcopy(original)
        mutate(row)
        try:
            check(row)
        except ValueError:
            continue
        raise AssertionError(f'accepted invalid trace {index}')
    print('Rejected',len(cases),'independent mutations of a real Windows observation')


if __name__=='__main__':
    if len(sys.argv)==2:
        mutations(Path(sys.argv.pop()))
    unittest.main()
