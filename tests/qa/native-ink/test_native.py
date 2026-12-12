"""No GL or application. Verify that the analyzer rejects the wrong runtime and missing/late ink."""
from pathlib import Path
import sys
import unittest

here=Path(__file__).resolve().parent
sys.path.extend(str(here.parent/name) for name in ('raster-equality','first-ink'))
from native import scene_pair, verify_device


class TestOracle(unittest.TestCase):
    def test_backend(self):
        intel=dict(qpa='windows',qt='6.12.1',quick='OpenGL',device='intel',ok=True,
                   vendor='Intel',renderer='Intel Graphics',version='4.6')
        sw=dict(intel,device='hosted',vendor='Mesa',renderer='llvmpipe')
        verify_device(intel,False)
        verify_device(sw,True)
        for bad in [sw,dict(intel,qpa='offscreen'),dict(intel,quick='software'),dict(intel,qt='6.12.0'),
                    dict(intel,renderer='Intel software'),dict(intel,ok=False)]:
            with self.assertRaises(ValueError):
                verify_device(bad,False)

    def test_pixels(self):
        gui=dict(known=True,hits=0,appendNs=0,firstGrabNs=8,stableCheckNs=17,firstSyncs=1,firstMask=15,first='a'*64,
                 stable='a'*64,empty='c'*64,geometry=[[i,j,10,20,30] for i,j in zip('ABCD',[1,2,1,3])])
        worker=dict(gui,hits=3)
        self.assertTrue(scene_pair(gui,worker,True))
        self.assertFalse(scene_pair(gui,dict(worker,firstMask=0,first=worker['empty']),True))
        for bad in [dict(worker,stable='b'*64),dict(worker,hits=0),dict(worker,firstSyncs=0),dict(worker,geometry=worker['geometry'][:3])]:
            with self.assertRaises(ValueError):
                scene_pair(gui,bad,True)


if __name__=='__main__':
    unittest.main()
