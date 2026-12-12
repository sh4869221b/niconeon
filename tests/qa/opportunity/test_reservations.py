"""Synthetic positive and failure controls for reservation attribution."""
from collections import defaultdict
import unittest

from reservations import reservation


def log():
    d=defaultdict(list)
    def add(t,n,i=0,arg=0,x=0):
        d[n].append([t,n,i,arg,x,0,0,0])
    add(1,'seek')
    add(2,'query',25000,1)
    add(3,'preview',2)
    add(4,'reserved',2,1,2)
    add(5,'work',2,1)
    add(6,'publish',2,1)
    add(7,'claim',2,1)
    add(8,'landed',25033)
    add(9,'carry',2)
    for i in range(1,15):
        add(0 if i<12 else 10 if i<14 else 20,'admit',i)
    add(11,'proposal',12,-2)
    add(12,'hits',2)
    add(13,'appendEnd',12)
    return d


def inspect(d):
    return reservation(d,{},2)


class Cases(unittest.TestCase):
    def test_receipt_and_draw_remain_distinct(self):
        r=inspect(log())
        self.assertTrue(r['claimed'])
        self.assertFalse(r['first_receipt'] or r['first_gl'])
    def test_posted_is_not_reserved(self):
        for posted in (0,1):
            d=log()
            d['query'][0][3]=posted
            d['reserved'][0][3]=0
            del d['carry']
            r=inspect(d)
            self.assertEqual(bool(posted),r['posted'])
            self.assertFalse(r['reserved'] or r['claimed'])
    def test_cannot_carry_cancelled_or_partial(self):
        for n in ['claim','publish','hits','query']:
            d=log()
            del d[n]
            with self.assertRaises(ValueError):
                inspect(d)
        d=log()
        d['publish'][0][2]=1
        with self.assertRaises(ValueError):
            inspect(d)
        d=log()
        d['interrupted'].append([6,'interrupted',0,0,0,0,0,0])
        with self.assertRaises(ValueError):
            inspect(d)
    def test_reissue_is_not_first_dispatch(self):
        d=log()
        del d['carry']
        del d['hits']
        d['decline']=[[9,'decline',2,0,0,0,0,0]]
        d['dispatch']=[[14,'dispatch',0,0,0,0,0,0]]
        self.assertIsNone(inspect(d)['replacement'])
        d['work'].append([15,'work',2,0,0,0,0,0])
        self.assertEqual(inspect(d)['replacement'],'dispatch')
        d['work'][-1][2]=1
        self.assertIsNone(inspect(d)['replacement'])
    def test_foreign_or_late_reservation(self):
        for idx,value in [(0,8.5),(2,1)]:
            d=log()
            d['reserved'][0][idx]=value
            with self.assertRaises(ValueError):
                inspect(d)
    def test_join_and_late_publication(self):
        d=log()
        del d['carry']
        d['keep']=[[9,'keep',2,0,0,0,0,0]]
        d['join']=[[12,'join',2,0,0,0,0,0]]
        d['publish'][0][0]=21
        d['claim'][0][0]=22
        d['hits'][0][0]=23
        d['end']=[[30,'end',28500,25,52000,0,0,0]]
        self.assertTrue(inspect(d)['claimed'])
        d['join'][0][2]=1
        with self.assertRaises(ValueError):
            inspect(d)

    def test_guaranteed_receipt_is_not_sufficient_for_submission(self):
        ids={i:dict(first_ink_sync=3,receipt_sync=3,first_pose=4,first_gl=4) for i in [12,13]}
        r=reservation(log(),ids,2)
        self.assertTrue(r['first_gl'] and r['first_receipt'])
        ids[12]['first_gl']=5
        r=reservation(log(),ids,2)
        self.assertTrue(r['first_receipt'] and not r['first_gl'])


if __name__=='__main__':
    unittest.main()
