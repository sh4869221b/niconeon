# Instrument only a disposable copy of the pinned dependency on hosted CI.
# Do not ship these binaries, change go.mod, or expose media/profile data.
import os, pathlib, shutil, subprocess
assert os.environ['RUNNER_ENVIRONMENT']=='github-hosted'
assert os.environ['RUNNER_ARCH']=='ARM64'
work = pathlib.Path(os.environ['RUNNER_TEMP'])
def go(*args):
    return subprocess.check_output(['go', *args],text=True).strip()
go('mod','download')
go('mod','verify')
src=pathlib.Path(go('list','-mod=readonly','-m','-f','{{.Dir}}','github.com/egoist/mygo'))
assert src.name.endswith('1cd7568aff24')
dst=work/'trace-mygo'
shutil.copytree(src,dst,copy_function=shutil.copyfile)
for ext in ['mod','sum']:
    shutil.copyfile('go.'+ext, work/('diagnostics.'+ext))
mod='-modfile='+str(work/'diagnostics.mod')
go('mod','edit',mod,'-replace=github.com/egoist/mygo='+str(dst))
path=dst/'ui/video/mf_start_windows.go'
s=path.read_text()
def replace(old,new):
    global s
    assert s.count(old)==1,old
    s=s.replace(old,new)
replace('"errors"', '"errors"\n "fmt"\n "os"')
replace('type mfStart struct {', '''type mfStart struct {
    ticks, freshCount, transfers int
    lastPTS int64
    lastClock float64''')
replace('s := e.start\n', '''s := e.start
    s.ticks++
    if s.ticks == 180 || s.ticks == 600 {
        e.mu.Lock()
        seeks, state := e.seekEvents, e.state
        e.mu.Unlock()
        if out,err:=os.OpenFile(os.Getenv("STARTUP_OUTPUT"),os.O_CREATE|os.O_APPEND|os.O_WRONLY,0600);err==nil{
            fmt.Fprintf(out,"MF ticks=%d state=%d phase=%d preroll=%t stepped=%t reseeked=%t ready=%d paused=%d seeking=%d clock=%.6f seekEvents=%d before=%d fresh=%d lastPTS=%d lastClock=%.6f transfers=%d\\n",s.ticks,state,s.phase,s.prerolled,s.stepped,s.reseeked,call(e.engine,engineGetReadyState),call(e.engine,engineIsPaused),call(e.engine,engineIsSeeking),callGetDouble(e.engine,engineGetCurrentTime),seeks,s.seekBefore,s.freshCount,s.lastPTS,s.lastClock,s.transfers)
            out.Close()
        }
    }
''')
replace('seeking := call(e.engine, engineIsSeeking) != 0','''seeking := call(e.engine, engineIsSeeking) != 0
    if fresh {s.freshCount++;s.lastPTS=pts}''')
replace('if !mfStartMatches(s.target, clock, pts) || !transfer() {','''s.lastClock=clock
    if !mfStartMatches(s.target, clock, pts) {return false}
    s.transfers++
    if !transfer() {''')
replace('s.phase = startReady', '''if s.reseeked && s.rejectedPTS > 0 {
        if out,err:=os.OpenFile(os.Getenv("STARTUP_OUTPUT"),os.O_CREATE|os.O_APPEND|os.O_WRONLY,0600);err==nil{
            fmt.Fprintf(out,"MF recovered after reseek rejected=%d accepted=%d clock=%.6f steps=%t\\n",s.rejectedPTS,pts,clock,s.stepped)
            out.Close()
        }
    }
    s.phase = startReady''')
if os.environ['BATCH']=='1':
    replace('if s.phase == startPreroll {','''if s.phase == startPreroll {
        if s.reseeked && s.rejectedPTS>0 && fresh && pts==s.rejectedPTS {
            return media.Picture{},false,false
        }''')
    replace('s.reseeked = true','''s.reseeked = true
        if !s.stepped {
            if !e.playPreroll(s) { return e.startError("second preroll failed") }
            return media.Picture{}, false, false
        }''')
else:
    replace('type mfStart struct {','''type mfStart struct {
        bounce bool''')
    replace('s.reseeked = true','''s.reseeked = true
        if !s.stepped {
            s.bounce=true
        }''')
    replace('return !failed(callSetDouble(e.engine, engineSetCurrentTime, s.target.Seconds()))','''at:=s.target.Seconds()
        if s.bounce {at=0.25}
        return !failed(callSetDouble(e.engine, engineSetCurrentTime, at))''')
    replace('if seeked && !seeking {','''if seeked && !seeking {
            if s.bounce {
                s.bounce=false
                if !e.seekStart(s) { return e.startError("failed to restore zero") }
                return media.Picture{},false,false
            }''')
path.write_text(s)
with open(os.environ['GITHUB_ENV'],'a') as f:
    print('GOFLAGS='+mod,file=f)
