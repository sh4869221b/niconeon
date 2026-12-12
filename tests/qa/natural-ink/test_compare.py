"""Small detector controls. No Qt, GPU or input files."""
from compare import inspect, eligible, TIMES, IDS
import unittest


def data():
    rows = []
    def note(key,*args):
        rows.append([1+len(rows),key,*args,*([0]*(6-len(args)))])
    note('startup')
    note('fetch')
    note('available',25)
    note('opened',25)
    note('video')
    note('swap')
    note('pos')
    note('appendEnd',1,2,1234)
    oracle=[]
    hashes={}
    for i,t in zip(IDS,TIMES):
        if i==12:
            note('seek',4500)
            note('landed',25000)
        note('emit',i,t,t,i in [12,13])
        note('admit',i)
        s=max(i,2)
        oracle.append([i,t,60,42,5,42,8,30,60,42,str(s)])
        hashes[str(s)]=str(s)
        note('receive',s,i,1,10080,60,42)
        note('view',i,0,640,480,1)
        for k in ['snapshot','sync']:
            note(k,i,i,630,10,60,s)
        for n in [i*2,i*2+1]:
            note('draw',n,i)
            note('pose',i,n,630,10,60,s)
            note('gl',i,n)
    note('end',28500,25,52000)
    return dict(events=rows,oracle=oracle,sprites=hashes,renderer='llvmpipe',vendor='mesa',gl='4.6',
                qpa='windows',qt='6.12.1',invalid=False,late=False,arm='gui',pixels=False)


def read(d):
    return inspect(d,'fresh','gui','pixels' if d['pixels'] else 'timing',True)


class Control(unittest.TestCase):
    def test_edge(self):
        o = data()['oracle'][0]
        for x,want in [(635,False),(634.99,True),(-42,False),(-41.99,True)]:
            self.assertEqual(eligible([0,0,0,0,x,10],o,(640,480,1)),want)

    def test_real_first_vs_eventual(self):
        d=data()
        self.assertFalse(read(d)['first_miss'])
        d['events']=[e for e in d['events'] if not (e[1]=='gl' and e[3]==2)]
        self.assertEqual(read(d)['first_miss'],[1])
        d['events']=[e for e in d['events'] if not (e[1]=='gl' and e[3]==3)]
        self.assertEqual(read(d)['unobserved'],[1])
        d['pixels']=True
        self.assertEqual(read(d)['unproven_pixels'],IDS[1:])

    def test_missing_or_corrupt(self):
        for k in ['emit','admit','landed','video','end']:
            d=data()
            d['events']=[e for e in d['events'] if e[1]!=k]
            with self.assertRaises(ValueError):
                read(d)
        d=data()
        d['sprites']['2']='other'
        with self.assertRaises(ValueError):
            read(d)
        d=data()
        d['events'].append(next(e for e in d['events'] if e[1]=='gl'))
        with self.assertRaises(ValueError):
            read(d)


if __name__=='__main__':
    unittest.main()
