"""Disposable Windows controls for the picture-sampling review. Never shipped."""
from pathlib import Path
import json
import re
import shutil
import subprocess
import sys

root = Path.cwd()
expected_head = '0277f678f02e9eba14bde28aeccb344b84f2ad18'
def run(*argv):
    return subprocess.check_output(argv, text=True).strip()

def replace_one(s, before, after):
    assert s.count(before) == 1, before
    return s.replace(before, after)

assert run('git','rev-parse','HEAD') == expected_head
assert run('git','status','--porcelain','--untracked-files=no') == ''
print('Control source:', expected_head, flush=True)
source = (root / 'playback_windows_test.go').read_text()
mod = Path(run('go','list','-mod=readonly','-m','-f','{{.Dir}}','github.com/egoist/mygo'))
copy = root.parent / 'p2-mygo'
shutil.copytree(mod, copy, copy_function=shutil.copyfile, dirs_exist_ok=True)
shutil.copyfile('go.mod','review.mod')
shutil.copyfile('go.sum','review.sum')
subprocess.run(['go','mod','edit','-modfile=review.mod','-replace=github.com/egoist/mygo=../p2-mygo'], check=True)
mf = copy / 'ui/video/mf_windows.go'
# Use the actual system engine. Change only its current playback rate.
mf.write_text(mf.read_text()+"""
func WrongNativeRate53() (uint32,float64,float64) {
    value,_:=engines.Load(lastEngine.Load())
    e:=value.(*mfEngine)
    hr:=callSetDouble(e.engine,engineSetPlaybackRate,1.5)
    return uint32(hr),callGetDouble(e.engine,23),callGetDouble(e.engine,21)
}
""")

# Stall just before Recorder.Frame, inside the actual bracket. The half-window
# delay exactly matches the review example. It is solely a deliberate fault.
source=replace_one(source,'acquirePicture := func() time.Duration {', """
            delay53 := false
            acquirePicture := func() time.Duration {
                if delay53 {
                    delay53 = false
                    time.Sleep(rateWindow / 2)
                }
""")
source=replace_one(source,'pictureStart := readPicture()', """
                delay53 = label == "late-start"
                pictureStart := readPicture()""")
source=replace_one(source,'pictureEnd := readPicture()', """
                delay53 = label == "late-end" || label == "native-mismatch"
                pictureEnd := readPicture()""")
# Keep the exact PR's samplePicture, clock, marker and both error checks.
# Drive only the requested transition on the real silent and AAC fixtures.
a = source.index('for _, rate := range []float64{2, 1.5, 1} {')
b = source.index('p.setRate(2)\n\t\t\tif !s.Paused()', a)
tags='mygo_nowebview,mygo_noinspector,mygo_danmaku_render'
for name,labels in [('positive','"late-start", "late-end"'),('negative','"native-mismatch"')]:
    control = source[:a] + """
            for _, label := range []string{""" + labels + """} {
                p.setRate(1.5)
                measure("prior",1.5)
                if !p.setRate(1) || s.Rate()!=1 { t.Fatal("normal selection failed") }
                if label=="native-mismatch" {
                    hr,current,def:=video.WrongNativeRate53()
                    t.Logf("injected native mismatch: hr=%x selected=%g current=%g default=%g",hr,s.Rate(),current,def)
                    if hr!=0 || current!=1.5 || def!=1 || s.Rate()!=1 { t.Fatal("wrong control") }
                }
                measure(label,1)
            }
            pause()
            """ + source[b:]
    overlay=root/(name+'.txt')
    overlay.write_text(control)
    (root/(name+'.json')).write_text(json.dumps({'Replace':{str(root/'playback_windows_test.go'):str(overlay)}}))
    command=['go','test','-mod=readonly','-modfile=review.mod','-overlay='+name+'.json','-tags',tags]
    if len(sys.argv)>1 and sys.argv[1]=='compile':
        subprocess.run(command+['-c','-o',name+'.exe','.'],check=True)
        continue
    print('Testing '+name+' control', flush=True)
    res = subprocess.run(command+['-run','^TestWindowsPlayback$','-count=1','-json','.'], stdout=subprocess.PIPE, encoding='utf-8',timeout=150)
    events=[json.loads(x) for x in res.stdout.splitlines()]
    outputs=[e.get('Output','').strip() for e in events if e.get('Action')=='output']
    print('\n'.join(outputs), flush=True)
    assert all(e['Action'] not in ('skip','build-fail') for e in events)
    assert res.returncode == (0 if name=='positive' else 1), (name, res.returncode)
    failures=[e.get('Test','') for e in events if e['Action']=='fail']
    if name=='negative':
        assert sorted(failures)==sorted(['TestWindowsPlayback/silent.mp4','TestWindowsPlayback/sync.mp4','TestWindowsPlayback','']), failures
    else:
        assert not failures, failures
    for clip in ['silent.mp4','sync.mp4']:
        sub='TestWindowsPlayback/'+clip
        out=[e.get('Output','').strip() for e in events if e.get('Test')==sub and e['Action']=='output']
        for label in (['late-start','late-end'] if name=='positive' else ['native-mismatch']):
            row,=[line for line in out if label+': selected 1×, measured' in line]
            spans=re.search(r'picture spans=\[([^\]]+)\]/\[([^\]]+)\] \(limit 40ms\)',row)
            assert spans, row
            left,right=[p.split() for p in spans.groups()]
            delayed = left if label=='late-start' else right
            assert len(delayed)==2 and re.match(r'^[4-9]\d\d(\.\d+)?ms$', delayed[0]), row
        if name=='negative':
            assert sum('injected native mismatch: hr=0 selected=1 current=1.5 default=1' in x for x in out)==1,out
            # Require BOTH real t.Errorf paths. Any unrelated failure is fatal.
            misses=[x for x in out if 'requested ' in x]
            assert len(misses)==2 and 'got 1.5' in misses[0] and 'picture advanced at 1.' in misses[1],misses
            for x in misses:
                value=float(x.split()[-1].rstrip('×'))
                assert 1.3 <= value <= 1.7, x
            unknown=[x for x in out if 'playback_windows_test.go:' in x and not any(t in x for t in ('D3D11 WARP=','readback:', 'selected ', 'injected native mismatch:', 'requested ', 'confirmed=', 'media='))]
            assert not unknown,unknown
        print(name,clip,'verified',flush=True)
