from copy import deepcopy
import unittest
from analyze import inspect, names


class TestLedger(unittest.TestCase):
    def setUp(self):
        self.d = dict(mode="named8", rate=40, offered=1200, emitted=names(40), admitted=names(40),
                      qos_drop=0, coalesced=0, queue_drop=0, bad=0, duplicates=0, overflow=False,
                      ids=[[True,True,True,100,i+1,2,3,4,5,7,i+1] for i in range(1200)],
                      frames=[[i*10**9,10000,5000,2000,10,4,1,1,1200,1200,1200,16,0,0,True]
                              for i in range(1,30)], swaps=[i*10**9 for i in range(1,30)])

    def test_ledger(self):
        self.assertTrue(inspect(self.d)["strict_all_ids"])
        for field in ("overflow","bad","duplicates","coalesced","qos_drop","queue_drop"):
            with self.assertRaises(ValueError):
                inspect(dict(self.d, **{field:1}))
        for idx, value in ((5,9),(7,2),(8,1199),(11,4),(12,1),(13,1),(14,False)):
            d=deepcopy(self.d)
            d["frames"][10][idx]=value
            with self.assertRaises(ValueError):
                inspect(d)
        for idx, value in ((0,False),(2,False),(4,2),(5,10),(6,-1),(7,-1),(8,150),(10,2)):
            d=deepcopy(self.d)
            d["ids"][0][idx]=value
            with self.assertRaises(ValueError):
                inspect(d)

    def test_separate_loss(self):
        self.d["ids"][0]=[True,False,False,-1,1,2,-1,-1,-1,7,1]
        self.d["ids"][1]=[True,True,False,-1,2,2,3,4,-1,7,2]
        for f in self.d["frames"]:
            f[8]=f[9]=1198
        result=inspect(self.d)
        self.assertFalse(result["strict_all_ids"])
        self.assertEqual(result["last_observed_missing"],{"no_bake":1,"unplaced":1})


if __name__=="__main__":
    unittest.main()
