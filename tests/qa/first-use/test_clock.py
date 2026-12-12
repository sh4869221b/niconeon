"""Hand-constructed observations only. No Qt or desktop access."""
import importlib.util
from pathlib import Path
import sys

root = Path(sys.argv[1]).resolve()
sys.path.insert(0,str(root))
spec = importlib.util.spec_from_file_location('qualify',root/'first-use.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

geometry = [['A',1],['B',2],['C',1],['D',3]]
gui = dict(geometry=geometry,firstMask=15,stable='a'*64,first='a'*64,empty='b'*64)
scene = dict(gui,scenario='lead',known=True,firstSyncs=1,initialOffer=3,hits=3,grabHits=3,finalHits=3,
             mismatch=0,preempt=0)
events = []


def add(name,lane=1,key=0):
    events.append([len(events),name,len(events)+1,lane,key,0])
    return len(events)


add('previewRequest')
add('submitLock')
add('threadBegin',2)
add('submitAcquired')
add('enqueue')
add('dequeueLocked',2)
add('outsideLock',2,1)
for i in (1,2,3):
    for name in ('recipe','metricsBegin','advanceBegin','advanceEnd','sized','paintBegin','paintEnd'):
        add(name,2,i)
add('publishLock',2)
add('publishAcquired',2)
add('releaseBefore',2,3)
add('releaseAfter',2)
add('unlocked',2)
add('claimLock',1,1)
add('claimAttempt',1,1)
add('acquired')
origin = add('admit')
add('atAdmission')
for i in (1,2,3):
    for name in ('metricsBegin','advanceBegin','advanceEnd'):
        add(name,1,i)
for i in range(3):
    add('handoff')
append = add('appendEnd')
grab = add('grabBegin')
add('afterAnimating')
add('pollBegin')
add('pollEnd')
add('syncBegin',0,5)
add('receipt',0,3)
add('syncEnd',0,5)
end = add('grabEnd')
stable = add('stable')
add('done')
scene.update(admissionNs=origin,appendNs=append-origin,beforeGrabNs=grab,
             firstGrabNs=end-origin,stableCheckNs=stable-origin)


def audit(row=scene,trace=events):
    return module.analyze(row,gui,trace,'lead')['firstEqual']


def reject(row=scene,trace=events):
    try:
        audit(row,trace)
    except ValueError:
        return
    raise AssertionError('undetected mutation')


assert audit()
assert not audit(dict(scene,firstMask=0))
assert not audit(dict(scene,first=gui['empty']))
assert not audit(dict(scene,grabHits=2,hits=2))
reject(dict(scene,stable=gui['empty']))
reject(dict(scene,appendNs=scene['appendNs']+1))
reject(dict(scene,geometry=scene['geometry'][1:]))
reject(trace=events[:6]+events[7:])
reject(trace=[[i,n,t,l,(2 if n=='receipt' else k),cpu] for i,n,t,l,k,cpu in events])
for name in ('claimLock','claimAttempt','paintEnd','pollEnd'):
    reject(trace=[[i,('unused' if n==name else n),t,l,k,cpu] for i,n,t,l,k,cpu in events])
for name in ('metricsBegin','paintEnd','publishAcquired','handoff','acquired'):
    reject(trace=[[i,n,t,(0 if n==name else l),k,cpu] for i,n,t,l,k,cpu in events])
print('1 positive + 17 negative parser controls passed')
