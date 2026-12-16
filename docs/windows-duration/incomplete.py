"""Keep an aborted diagnostic run separate from complete switch tests."""
import re,json,sys
from pathlib import Path
from confirm import csv_rows

def partial(folder):
    text=(folder/'recovery.txt').read_text(encoding='utf-8-sig').splitlines()
    data=csv_rows(folder/'recovery.csv')
    using=lambda tag:[r for r in text if r.startswith(tag)]
    attempts=using('TIMEOUT attempt=')
    assert [int(re.search(r'attempt=(\d+)',r)[1]) for r in attempts]==[4,14,16,20,32,44]
    assert all('target=2' in r and '再生中' in r and '再生終了' in r for r in attempts)
    pid=data[0]['pid']; hwnd=data[0]['hwnd']
    assert len(data)==44 and data[-1]['step']=='43'
    assert all(r['pid']==pid and r['hwnd']==hwnd for r in data)
    for tag in ('TIMEOUT attempt=','RECOVERY old=','RETRIED attempt='):
        rows=using(tag)
        assert len(rows)==6 and all(('PID='+pid) in r and ('HWND='+hwnd) in r for r in rows)
    diagnostics=using('DIAGNOSTICS attempt=')
    start=[x for x in diagnostics if x.endswith('START_TIMEOUT')]
    assert len(start)==6 and all('最初の映像の読み込みで失敗' in x for x in start)
    assert len(using('RECOVERED-PICTURE '))==6 and len(using('RETRIED '))==6
    assert len(using('FINAL FAILURE '))==1 and not using('PID ')
    assert using('>> TerminatingError(): "No one active, restored バージョン情報 window.')
    return dict(pid=pid,hwnd=hwnd,completed_measurements_after_initial_open=43,attempted_switches=44,
                initial_loading_timeouts=len(start),old_playback_observed=6,reselected_same_process=6,
                reason='Post-retry package information window was not confirmed active on attempt 44',normal_exit_observed=False)
if __name__=='__main__':
    print(json.dumps(partial(Path(sys.argv[1])),indent=2))
