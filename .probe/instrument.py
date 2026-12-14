"""Diagnostic branch only. Instruments a disposable copy of the verified module."""
from pathlib import Path
import json
import shutil
import subprocess

root = Path.cwd()
probe = Path(__file__).parent
def patch(src, before, after):
    assert src.count(before) == 1, before
    return src.replace(before, after)

mod = subprocess.check_output(['go','list','-mod=readonly','-m','-f','{{.Dir}}','github.com/egoist/mygo'],text=True).strip()
copy = root.parent / 'trace-mygo-e'
shutil.copytree(mod, copy, copy_function=shutil.copyfile)
shutil.copyfile('go.mod','trace.mod')
shutil.copyfile('go.sum','trace.sum')
subprocess.run(['go','mod','edit','-modfile=trace.mod','-replace=github.com/egoist/mygo=../trace-mygo-e'], check=True)
mf = copy / 'ui/video/mf_windows.go'
src = mf.read_text()
src = patch(src, 'e.pausedSeek.transferred(pts)', 'lastPTS53 = time.Duration(pts)*100\n            e.pausedSeek.transferred(pts)')
src += (probe/'observe.txt').read_text()
mf.write_text(src)
test = root / 'playback_windows_test.go'
src = test.read_text()
src = patch(src, 'measure := func(label string, rate float64) {', (probe/'frame.txt').read_text()+'\n            measure := func(label string, rate float64) {')
src = patch(src, 'start, ok := s.ConfirmedPosition()', '''beforeRead := time.Now()
                start, ok := s.ConfirmedPosition()''')
src = patch(src,'begin := time.Now()', '''begin := time.Now()
                head := snapshot()
                headRead := begin.Sub(beforeRead)''')
src = patch(src, 'end, ok := s.ConfirmedPosition()', '''beforeEnd := time.Now()
                end, ok := s.ConfirmedPosition()''')
src = patch(src, 'elapsed := time.Since(begin)', '''elapsed := time.Since(begin)
                endRead := time.Since(beforeEnd)
                tail := snapshot()''')
src = patch(src, 'if measured < rate-0.2 || measured > rate+0.2 {', '''outside := measured < rate-0.2 || measured > rate+0.2
                wrong = outside
                if outside || label != "prior" {
                    t.Logf("trace %s %d %s %.4fx setter=%v first=%v read=(%v,%v) media=(%v,%v) PTS=%.4fx RGB=%.4fx frame=%.4fx from=%+v to=%+v actions=%s",
                        name, cycle, label, measured, setter, firstAt, headRead, endRead, start,end,
                        float64(tail.PTS-head.PTS)/float64(elapsed), float64(tail.RGB-head.RGB)/float64(elapsed),
                        float64(tail.Frame-head.Frame)/float64(elapsed),head,tail,video.History53())
                }
                if outside {''')
src = patch(src, 'p.setRate(rate)\n\t\t\t\tmeasure("continuous", rate)', '''video.Reset53()
                p.setRate(rate)
                setter = snapshot()
                firstAt = at
                measure("continuous", rate)''')
src = patch(src, 'p.setRate(2)\n\t\t\tif !s.Paused()', (probe/'scenario.txt').read_text()+'''            p.setRate(2)
            if !s.Paused()''')
test_out = root / 'trace.txt'
test_out.write_text(src)
(root/'trace.json').write_text(json.dumps({'Replace':{str(test):str(test_out)}}))
