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
copy = root.parent / 'trace-mygo-g'
shutil.copytree(mod, copy, copy_function=shutil.copyfile, dirs_exist_ok=True)
shutil.copyfile('go.mod','trace.mod')
shutil.copyfile('go.sum','trace.sum')
subprocess.run(['go','mod','edit','-modfile=trace.mod','-replace=github.com/egoist/mygo=../trace-mygo-g'], check=True)
mf = copy / 'ui/video/mf_windows.go'
src = mf.read_text()
src = patch(src, 'e.pausedSeek.transferred(pts)', 'lastPTS53 = time.Duration(pts)*100\n            e.pausedSeek.transferred(pts)')
src += (probe/'observe.txt').read_text()
src += """
func OverrideCurrent53(rate float64) bool {
    engine,_:=engines.Load(lastEngine.Load())
    e:=engine.(*mfEngine)
    return callSetDouble(e.engine,engineSetPlaybackRate,rate)==0
}
"""
mf.write_text(src)
test = root / 'playback_windows_test.go'
src = test.read_text()
src = patch(src, 'measure := func(label string, rate float64) {', (probe/'frame.txt').read_text().split('var setter')[0]+'\n            measure := func(label string, rate float64) {')
src = patch(src, 'p.setRate(2)\n\t\t\tif !s.Paused()', (probe/'controls.txt').read_text()+"            p.setRate(2)\n            if !s.Paused()")
shutil.copyfile(probe/'clock.txt', root/'playback_clock_test.go')
test_out = root / 'trace.txt'
test_out.write_text(src)
(root/'trace.json').write_text(json.dumps({'Replace':{str(test):str(test_out)}}))
