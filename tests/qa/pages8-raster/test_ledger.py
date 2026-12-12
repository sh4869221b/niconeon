import unittest
from copy import deepcopy
from ledger import observe
from analyze import names


def fixture():
    return dict(mode="pages8", consumer_changes=0, observer="trace", rate=40, offered=1200, emitted=names(40), admitted=names(40),
                qos_drop=0, coalesced=0, queue_drop=0, bad=0, duplicates=0, overflow=False, overlay=[1264,661,1],
                ids=[[True,True,True,10000,i+1,2,6*i+4,9500,9700,9800,i+1] for i in range(1200)],
                queue=[[6*i+3,6*i+3,6*i+5,9400,1,1,0] for i in range(1200)],
                attempts=[[i+1,6*i+3,6*i+5,-1,0] for i in range(1200)],
                first_snapshot=[3]*1200, last_sync=10500,
                frames=[[i*10**9,10000,5000,2000,10,4,1,3,1200,1200,1200,16,0,0,False]
                        for i in range(1,30)], swaps=[i*10**9 for i in range(1,30)])


class Ledger(unittest.TestCase):
    def test_retry(self):
        x = fixture()
        x["attempts"][0][3:] = [100,1]
        x["attempts"].append([1,8100,8220,-1,0])
        x["queue"][0] = [3,8100,8220,9400,111,2,1]
        x["ids"][0] = [True,False,False,-1,1,2,4,9500,-1,7000,1]
        y = observe(x)
        self.assertEqual(y["disposition"], {"late_retry":1, "submitted":1199})
        self.assertEqual(y["withdrawals_by_reason"], {"active_displaced":1})
        self.assertEqual(y["regenerated_ids"],1)
        self.assertEqual(y["delay"]["withdraw_to_retry_start"]["max_ms"],.008)
        del x["attempts"], x["queue"]
        x["observer"] = "control"
        self.assertEqual(observe(x)["disposition"]["late_after_first_unknown_retry"], 1)

    def test_missing(self):
        x = fixture()
        for i in range(4):
            x["ids"][i] = [True,False,False,-1,i+1,2,6*i+4,-1,-1,10500,i+1]
            x["queue"][i][3] = -1
            if i:
                x["queue"][i][6] = 1
                x["attempts"][i][3:] = [200,i]
        y = observe(x)
        self.assertEqual(y["regeneration_count"],0)
        self.assertEqual(y["missing_by_observation"],{"open_at_cutoff":4})
        self.assertEqual(y["disposition"],{"submitted":1196,"held_at_cutoff":1,
                         "deferred_at_cutoff":1,"discarded_inactive":2})

    def test_negative(self):
        x = fixture()
        self.assertEqual(observe(x)["disposition"], {"submitted":1200})
        for field, pos, invalid in [("ids",10,52),("ids",7,10),("queue",4,1000),("queue",6,3),
                                    ("attempts",0,5),("attempts",3,8),("attempts",4,1)]:
            bad = deepcopy(x)
            bad[field][0][pos] = invalid
            with self.assertRaises(ValueError):
                observe(bad)
        for k, v in (("observer","control"),("last_sync",7),("overflow",True),("consumer_changes",1),("attempts",x["attempts"][:-1])):
            with self.assertRaises(ValueError):
                observe(dict(x, **{k:v}))


if __name__ == "__main__":
    unittest.main()
