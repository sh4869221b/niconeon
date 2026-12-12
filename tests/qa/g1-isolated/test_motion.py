"""Clock-only pipeline controls. No Qt execution."""
import unittest

from motion import analyze, f32, movement

IDS=[f"sm90001-dummy-{s}-{i}" for s in range(12) for i in range(3)]


def trace(stage):
    events=[]
    rows=[]
    cuts=[]
    def note(t,k,a=0,b=0,c=0,d=0):
        events.append([t,k,a,b,c,d])
        return len(events)
    def draw(t,x,seq,pub,paint=True,qt=True):
        rows.append([t-1,t+4,1,0,t+5,seq,36,2,IDS[0],x,t+6,t+7])
        n=len(events) if qt else 0
        cuts.append([t if qt else -1,t+3 if qt else -1,n,n,int(qt),t+1 if paint else -1,
                     int(paint),1,pub,[[key,x,10,f32(x),10,key in IDS[:2]] for key in IDS]])
    note(10,"bind")
    note(11,"tick",17,17)
    note(12,"submit",1)
    note(16,"ack",1,1,13,14)
    note(17,"commit",1,2,2,3)
    p=note(18,"publish",1,2)
    note(19,"notify",1,p)
    note(20,"update",1,p)
    draw(25,10,1,p)
    if stage=="no_qt_sync":
        draw(50,10,1,p,False,False)
    elif stage=="no_tick_between_syncs":
        draw(50,10,1,p,False)
    else:
        note(38,"tick",17,17)
        note(39,"submit",2)
        if stage.startswith("worker"):
            draw(50,10,1,p,False)
            begin,done={"worker_not_started":(53,54),"worker_running":(42,53),
                        "worker_done_before_gui_ack":(42,48)}[stage]
            note(56,"ack",2,2,begin,done)
            note(57,"commit",2,2,2,3)
        elif stage=="stale_ack":
            note(44,"ack",2,3,40,41)
            note(45,"stale",2,3)
            draw(50,10,1,p,False)
        else:
            note(44,"ack",2,2,40,41)
            note(45,"commit",2,2,2,3)
            p2=note(46,"publish",2,2)
            note(47,"notify",2,p2)
            if stage!="published_waiting_update":
                note(48,"update",2,p2)
            if stage=="success":
                draw(50,9,2,p2)
            else:
                draw(50,10,1,p,False)
    return dict(frames=rows,cuts=cuts,gui=events,orphan=0,event_overflow=0,overflow=0,
                admitted=IDS,submitted=IDS)


class Motion(unittest.TestCase):
    def test_cuts(self):
        for k in ("no_qt_sync","no_tick_between_syncs","worker_not_started","worker_running",
                  "worker_done_before_gui_ack","stale_ack","published_waiting_update","requested_but_no_paint"):
            with self.subTest(k=k):
                out=analyze(trace(k),0)
                self.assertEqual(out["retained_stage"],{k:1})
                self.assertEqual(out["retained_with_new_video"],{k:1})
        out=analyze(trace("success"),0)
        self.assertEqual(out["retained_stage"],{})
        self.assertEqual(out["common_bounds"]["moved"],1)

    def test_motion_behind_stationary_anchor(self):
        data=trace("success")
        data["frames"][1][9]=10
        data["cuts"][1][-1][0][1:5]=[10,10,10,10]
        report=analyze(data,0)
        self.assertEqual(report["gui_and_draw_counts"]["motion_hidden_by_anchor"],1)

    def test_false_cohort(self):
        data=trace("success")
        for f,c in zip(data["frames"],data["cuts"]):
            f[6]-=1
            c[9].pop()
        with self.assertRaisesRegex(ValueError,"Missing actual GL"):
            analyze(data,0)

    def test_retained_intersection_vs_unseen_and_commit_mask(self):
        data=trace("published_waiting_update")
        stage="published_waiting_update"
        for mask,level in ((3,"all_these_ids_committed"),(5,"some_of_these_ids_committed"),(12,"none_of_these_ids_committed")):
            data["gui"][-3][5]=mask
            result=analyze(data,0)
            self.assertEqual(result["retained_common_unchanged"],{stage:1})
            self.assertEqual(result["retained_common_new_video"],{stage:1})
            self.assertEqual(result["later_motion_commits"][stage],{level:1})
        for f,c in zip(data["frames"],data["cuts"]):
            for row in c[9]:
                row[5]=False
            f[7:10]=[0,"",0]
        result=analyze(data,0)
        self.assertEqual(result["retained_stage"],{stage:1})
        self.assertEqual(result["retained_common_unchanged"],{})

    def test_next_frame_and_empty_pull_are_not_late_ack(self):
        for pull in (True, False):
            data=trace("worker_done_before_gui_ack")
            data["arm"]="ready"
            g=data["gui"]
            g.insert(3,[15,"receipt",1,0,14,0])
            data["cuts"][0][2]=data["cuts"][0][3]=9
            for z in data["cuts"]:
                z[8]+=1
            g[7][3]=g[8][3]=7
            middle=[[32,"maintenance",0,0,0,0],[36,"animate",0,0,0,0]]
            if pull:
                middle[1][0]=45
                middle += [[46,"pull_empty",0,0,0,0]]
            g[9:11]=sorted(g[9:11]+middle+[[47,"phase_cost",1,0,0,0]])
            g.insert(-2,[55,"receipt",2,0,49,0])
            data["cuts"][1][2]=data["cuts"][1][3]=len(g)-3
            self.assertEqual(analyze(data,0)["retained_stage"],
                             {"not_ready_at_pull" if pull else "next_frame_request":1})
            g[-3][2]=1
            with self.assertRaises(ValueError):
                analyze(data,0)

    def test_precision(self):
        def coord(x):
            return {"id":(x,0,f32(x),0,True)}
        self.assertEqual(movement(coord(10),coord(10+1e-8)),"float_quantized")
        self.assertEqual(movement(coord(10),coord(10.1)),"moved")
        self.assertEqual(movement({},coord(10.1)),"no_common_bounds")

    def test_reject_invalid_join(self):
        for path,value in [(("orphan",),1),(("cuts",1,2),0),(("cuts",1,8),6),
                           (("cuts",1,9,0,3),5),(("cuts",1,9,1,0),IDS[0]),
                           (("gui",3,4),100),(("gui",4,5),0),(("gui",7,2),2)]:
            with self.subTest(path=path):
                data=trace("success")
                item=data
                for key in path[:-1]:
                    item=item[key]
                item[path[-1]]=value
                with self.assertRaises(ValueError):
                    analyze(data,0)


if __name__=="__main__":
    unittest.main()
