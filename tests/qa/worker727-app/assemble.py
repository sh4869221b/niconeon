"""Adapt the pinned native launcher, retaining all isolation and GL qualification checks."""
from pathlib import Path
import shutil
import sys

qa, kit = map(Path, sys.argv[1:])
root = Path(__file__).resolve().parent
shutil.copyfile(root/"README.md",kit/"README.md")
runner = (qa/"run.py").read_text(encoding="utf8")
def change(before, after):
    global runner
    if runner.count(before)!=1: raise ValueError("unexpected launcher anchor "+before)
    runner=runner.replace(before,after)
change('    kit = Path','    APP = args.raster+".exe"\n    kit = Path')
change('env["NICONEON_QA_ATLAS_MODE"] = args.mode','''env["NICONEON_QA_ATLAS_MODE"] = args.mode
        env["NICONEON_QA_RASTER"] = args.raster''')
change('payload["mode"] != args.mode', 'payload["raster"] != args.raster or payload["mode"] != args.mode')
change('"qa_mode": args.mode','"qa_mode": args.mode, "raster": args.raster')
change('choices=(40, 400)','choices=(40, 100, 200, 400)')
change('parser.add_argument("--mode", choices=MODES, default="pages8")',
       'parser.set_defaults(mode="pages8")\n    parser.add_argument("--raster",choices=("gui","worker"),required=True)')
(kit/"run.py").write_text(runner,encoding="utf8")

runner=(qa/"analyze.py").read_text(encoding="utf8")
change('rate in (40, 400)','rate in (40, 100, 200, 400)')
change('    active = set(x["admitted"])','''    active = set(x["admitted"])
    arm=x["raster"]
    raw=x["timing"]
    check(arm in ("gui","worker") and mode=="pages8" and not raw["testBarrier"],"wrong path")
    check(not raw["workerPaint" if arm=="gui" else "guiPaint"] and raw[arm+"Paint"],"wrong thread")
    check(all(t>=0 for v in raw.values() for t in v),"invalid elapsed time")
    check(len(x["paints"])==len(ids),"missing raster observations")
    begin, transfer, missing, rebaked=[],[],Counter(),0
    for key,row,paint in zip(offered,ids,x["paints"],strict=True):
        started,done,adopted,n=paint
        if key not in active:
            check(paint==[-1,-1,-1,0],"unadmitted raster")
            continue
        check((started>0)==(done>0)==(n>0) and (adopted>0)==(row[6]>0),"partial paint")
        if started>0:
            check(done>=started>=row[5]>0,"invalid worker timeline")
            begin.append(started-row[5])
        if adopted>=done>0:
            transfer.append(adopted-done)
        rebaked+=int(n>1)
        if row[3]<0:
            last=row[9]
            missing["no_snapshot" if last<0 else "not_baked" if not n else
                    "first_start_after_last" if started>last else "last_completion_after_last" if done>last else
                    "no_gui_receipt" if adopted<0 else "gui_after_last" if adopted>last else
                    "no_node" if row[7]<0 else "node_after_last" if row[7]>last else
                    "no_placement" if row[8]<0 else "no_draw"]+=1
    diagnostic=dict(elapsed={k:stats(v) for k,v in raw.items()},admit_to_first_start=stats(begin),
                    last_complete_to_last_gui=stats(transfer),rebaked_ids=rebaked,last_observation=dict(missing))''')
change('return dict(offered=len(ids)','return dict(raster=diagnostic,offered=len(ids)')
change('"source","candidate_archive_sha256","fixture_sha256","exe_sha256"','"source","candidate_archive_sha256","fixture_sha256"')
change('different input, executable or geometry','different input, build pair or geometry')
start=runner.index('    pair = a["mode"]')
end=runner.index('    names_list',start)
runner=runner[:start]+'''    pair = a["raster"],b["raster"]
    check(set(pair)=={"gui","worker"} and ra["raster"]==pair[0] and rb["raster"]==pair[1],"incompatible comparison")
    pins={file.lstrip("*"):digest for digest,file in (line.split(maxsplit=1) for line in
        Path(__file__).with_name("SHA256SUMS").read_text().splitlines())}
    check(all(r["exe_sha256"]==pins[r["raster"]+".exe"] for r in (ra,rb)),"unexpected executable")
'''+runner[end:]
change('capacity_only=pair in capacity','capacity_only=False')
runner=runner.replace('admit_to_bake','admit_to_gui_ready').replace('bake_to_node','gui_ready_to_node').replace('"cpu_raster"','"gui_ready"')
(kit/"analyze.py").write_text(runner,encoding="utf8")
