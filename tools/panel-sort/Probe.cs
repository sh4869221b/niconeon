// Observe an independent Windows test build with MYGO_FRAME_STATS on isolated runners.
// Never touch the user's desktop or files. Only capture this process's visible list.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Automation;
using AE = System.Windows.Automation.AutomationElement;

class Probe {
    [StructLayout(LayoutKind.Sequential)] struct FileData {
        public uint attrs, createLow, createHigh, accessLow, accessHigh, modifiedLow, modifiedHigh;
        public uint volume, sizeHigh, sizeLow, links, indexHigh, indexLow;
    }
    [DllImport("kernel32.dll")] static extern bool GetFileInformationByHandle(Microsoft.Win32.SafeHandles.SafeFileHandle h, out FileData f);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] static extern bool GetCursorPos(out long p);
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(long p);
    [StructLayout(LayoutKind.Explicit, Size=40)] struct Input {
        [FieldOffset(16)] public int mouseData;
        [FieldOffset(20)] public uint flags;
    }
    [DllImport("user32.dll")] static extern uint SendInput(uint count, Input[] inputs, int size);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint id);
    class Item {
        public string name { get; set; }
        public string id { get; set; }
        public override string ToString() { return name; }
    }
    class Panel {
        public int version { get; set; }
        public string folder { get; set; }
        public bool visible { get; set; }
        public int column { get; set; }
        public bool descending { get; set; }
        public double width { get; set; }
        public Item top { get; set; }
        public Item selected { get; set; }
    }
    class View {
        public string top, next, selected, pixel;
        public int visibleRows;
        public double firstHeight, selectedHeight;
        public override string ToString() {
            return String.Format("{0}/{1}({2:0.#}px) sel={3} visible={4} png={5}", top, next, firstHeight, selected ?? "-", visibleRows, pixel ?? "-");
        }
    }
    class Frame {
        public long Tick {get;set;}
        public string Kind {get;set;}
        public string Top {get;set;}
        public string Next {get;set;}
        public string Selected {get;set;}
        public string Place {get;set;}
        public bool Pending {get;set;}
        public bool Descending {get;set;}
        public bool Closed {get;set;}
        public string Detail {get;set;}
    }
    static long hitStart,hitEnd,requestBegin,requestEnd;
    static object Frames(string stage, View hit, Panel written, long started) {
        string raw=File.ReadAllText(Path.Combine(profile,"trace.json"));
        File.WriteAllText(Path.Combine(output,prefix+"-"+stage+"-trace.json"),raw);
        var events=json.Deserialize<Frame[]>(raw);
        var closing=events.Single(v=>v.Kind=="close");
        bool held=stage=="save" && prefix.Contains("-hold-");
        if(held) {
            var deliveries=events.Where(v=>v.Kind=="withheld").ToList();
            var late=events.Single(v=>v.Kind=="late");
            Require(deliveries.Count==1 && deliveries[0].Tick<closing.Tick && closing.Pending && late.Closed && late.Place==written.top.name,
                "expected exactly one result withheld until after normal close");
        } else Require(!events.Any(v=>v.Kind=="withheld"),"unexpected held result");
        var closed=events.Single(v=>v.Kind=="closed");
        var frames=events.Where(v=>v.Kind=="frame" && v.Top!="" && !v.Detail.Contains("(not shown)")).ToList();
        Require(frames.Count>0, "no displayed frames logged");
        var last=frames.Last();
        var first=frames.First();
        Require(last.Tick<=closing.Tick && closing.Tick<=closed.Tick && requestBegin<=closing.Tick && closed.Closed, "non-monotonic times");
        string phase=closing.Pending?"pending":closing.Top==""?"before-layout":"laid-out";
        string measured=hit==null?"-":hit.top;
        string selected=written.selected==null?"":written.selected.name;
        bool finalOK=last.Top==written.top.name && last.Selected==selected;
        double delta=hit==null?0:(last.Tick-hitEnd)*1000.0/Stopwatch.Frequency;
        Log(String.Format("WINDOW {0} phase={1} hit=[{2}] lastFrame=[{3}] closeLayout=[{4}] saved=[{5}] firstFrame=[{6}] choice=[{7}] frameAfterHitMs={8:0.000} finalOK={9}",
            stage,phase,measured,last.Top,closing.Top,written.top.name,first.Top,last.Selected,delta,finalOK));
        return new {frequency=Stopwatch.Frequency,started,hitStart=hit==null?0:hitStart,hitEnd=hit==null?0:hitEnd,
            requestBegin,requestEnd,firstTick=first.Tick,first=first.Top,lastTick=last.Tick,last=last.Top,
            lastNext=last.Next,lastSelected=last.Selected,phase,atClose=closing.Top,closeTick=closing.Tick,
            closedTick=closed.Tick,closedPlace=closed.Place,finalOK,frameCount=frames.Count};
    }
    static readonly JavaScriptSerializer json = new JavaScriptSerializer();
    static readonly Dictionary<string,Item> files = new Dictionary<string,Item>();
    static string exe, root, kind, output, dir, profile, path, prefix, selection;
    static bool small, chain;
    static System.Windows.Rect clip;
    static Process player;
    static AE window;
    static IntPtr hwnd;
    static Rectangle area;
    static int count;
    static string target, other;
    static Stopwatch time;
    static void Require(bool ok, string error) { if (!ok) throw new Exception(error); }
    static void Log(string message) {
        Console.WriteLine("{0} {1,5}ms {2}", prefix, time == null ? -1 : time.ElapsedMilliseconds, message);
    }
    static Item Identity(string name) {
        if (name == null) return null;
        using (var f = File.OpenRead(Path.Combine(dir, name))) {
            FileData d;
            Require(GetFileInformationByHandle(f.SafeFileHandle, out d), "read NTFS identity");
            return new Item { name=name, id=String.Format("{0:x8}{1:x8}{2:x8}{3:x8}{4:x8}",
                d.volume, d.indexHigh, d.indexLow, d.createHigh, d.createLow) };
        }
    }
    static void Verify(Item i) {
        if (i == null) return;
        Require(files.ContainsKey(i.name) && files[i.name].id == i.id && Identity(i.name).id == i.id, "wrong NTFS identity " + i.name);
    }
    static void Setup(bool descending) {
        profile = Path.Combine(root, chain ? "alternating" : "profile-" + prefix);
        string app = Path.Combine(profile, "NiconeonMyGo");
        Directory.CreateDirectory(app);
        path = Path.Combine(app, "file-panel.json");
        string movie = "合成 動画.mp4", comments = "合成 動画.comments.json";
        target = small ? (descending ? movie : comments) : (descending ? "084.mp4" : "043.mp4");
        other = small ? (descending ? comments : movie) : null;
        selection = small ? null : (descending ? "080.mp4" : "047.mp4");
        var initial = new Panel { version=1, folder=dir, visible=true, column=0, descending=descending, width=260, top=files[target], selected=small ? null : files[selection] };
        var seed=json.Deserialize<Dictionary<string,object>>(json.Serialize(initial));
        seed.Remove("selected");
        if (!small) seed.Remove("top");
        if(!chain || !File.Exists(path)) File.WriteAllText(path, json.Serialize(seed));
        File.Copy(path, Path.Combine(output, prefix + "-seed.json"));
    }
    static Panel Saved(string stage, bool descending) {
        string raw = File.ReadAllText(path);
        File.Copy(path, Path.Combine(output, prefix + "-" + stage + ".json"));
        var p = json.Deserialize<Panel>(raw);
        Log(stage + " " + raw);
        Require(p.folder == dir && p.version == 1 && p.width == 260 && p.column == 0 && p.descending == descending && p.visible, "wrong panel settings " + raw);
        Require(p.top != null && (small ? p.selected == null : p.selected != null && p.selected.name == selection), "wrong selection or missing top " + raw);
        Verify(p.top);
        Verify(p.selected);
        return p;
    }
    static AE Find(string name) {
        return window.FindFirst(TreeScope.Descendants, new PropertyCondition(AE.NameProperty, name));
    }
    static void Wait(Func<bool> check, string why) {
        var watch = Stopwatch.StartNew();
        do {
            if (player.HasExited) throw new Exception("unexpected exit " + player.ExitCode);
            try { if (check()) return; } catch (ElementNotAvailableException) {}
            Thread.Sleep(5);
        } while (watch.ElapsedMilliseconds < 10000);
        throw new Exception("timeout: " + why);
    }
    static string Dir(bool down) { return down ? "降順" : "昇順"; }
    static View Open(bool descending, bool initial=false) {
        string args="--profile-dir \"" + profile + "\"";
        if(chain) args+=" --demo \"" + Path.Combine(dir,"合成 動画.mp4") + "\"";
        player = Process.Start(new ProcessStartInfo(exe, args) {
            UseShellExecute=false, WorkingDirectory=Path.GetDirectoryName(exe)
        });
        Wait(delegate { player.Refresh(); hwnd=player.MainWindowHandle; return hwnd != IntPtr.Zero; }, "main window");
        window = AE.FromHandle(hwnd);
        Require(window.Current.ProcessId == player.Id, "wrong UI owner");
        System.Windows.Rect box=System.Windows.Rect.Empty;
        Wait(delegate {
            var list=Find("フォルダーの内容");
            if (list==null || list.Current.IsOffscreen) return false;
            box=list.Current.BoundingRectangle;
            return box.Height>60;
        }, "first folder view");
        Require(window.Current.BoundingRectangle.Contains(box) && box.Width>140 && box.Width<640 && box.Height<1800, "invalid clip " + box);
        clip=box;
        area=new Rectangle((int)Math.Ceiling(box.Left)+1,(int)Math.Ceiling(box.Top)+1,(int)box.Width-25,(int)box.Height-3);
        var first=ReadRows();
        Wait(delegate { return Find(Dir(descending)) != null && Find("現在のフォルダー " + dir) != null && Find(count+" 件") != null && Find(small || initial ? "選択 0 件" : "選択 1 件") != null; }, "UI settings and count");
        Wait(delegate { return Foreground(); }, "foreground");
        if(chain) {
            AE pause=null;
            Wait(delegate { player.Refresh(); pause=Find("一時停止"); return pause!=null && player.MainWindowTitle.Contains("再生中"); }, "synthetic movie playing");
            ((InvokePattern)pause.GetCurrentPattern(InvokePattern.Pattern)).Invoke();
            Wait(delegate { return Find("再生")!=null; }, "silent demo paused");
        }
        return first;
    }
    static bool Foreground() {
        uint pid;
        return hwnd != IntPtr.Zero && GetForegroundWindow()==hwnd && GetWindowThreadProcessId(hwnd, out pid)!=0 && pid==player.Id;
    }
    static void Close() {
        Require(Foreground(), "not foreground at close");
        long instant = time.ElapsedMilliseconds;
        requestBegin=Stopwatch.GetTimestamp();
        bool sent=player.CloseMainWindow();
        requestEnd=Stopwatch.GetTimestamp();
        Require(sent && player.WaitForExit(10000) && player.ExitCode==0, "normal close failed");
        Log("CloseMainWindow at " + instant + "ms exit=0");
        player.Dispose();
        player=null;
    }
    static View ReadRows() {
        View view=null;
        Wait(delegate { view=ReadTree(); return view!=null; }, "coherent list snapshot");
        return view;
    }
    static View ReadTree() {
        var req=new CacheRequest();
        req.TreeScope=TreeScope.Element;
        req.Add(AE.NameProperty);
        req.Add(AE.BoundingRectangleProperty);
        req.Add(AE.IsOffscreenProperty);
        req.Add(SelectionItemPattern.IsSelectedProperty);
        var visible=new SortedDictionary<double,string>();
        View v=new View();
        double y=Double.MaxValue;
        using (req.Activate()) {
            var all=window.FindAll(TreeScope.Descendants, new PropertyCondition(AE.ControlTypeProperty, ControlType.ListItem));
            foreach (AE item in all) {
                var data=item.Cached;
                if (!data.Name.StartsWith("ファイル ")) continue;
                string name=data.Name.Substring("ファイル ".Length);
                Require(files.ContainsKey(name), "non-fixture UI row");
                object sel=item.GetCachedPropertyValue(SelectionItemPattern.IsSelectedProperty, true);
                if (sel is bool && (bool)sel) {
                    if (v.selected!=null) return null;
                    v.selected=name;
                }
                var b=data.BoundingRectangle;
                double intersection=Math.Min(b.Bottom,clip.Bottom)-Math.Max(b.Top,clip.Top);
                if (data.IsOffscreen || intersection<=0) continue;
                if (name==v.selected) v.selectedHeight=intersection;
                if (visible.ContainsKey(b.Top)) return null;
                visible.Add(b.Top,name);
                if (b.Top<y) { y=b.Top; v.firstHeight=intersection; }
            }
        }
        if (visible.Count<2) return null;
        v.top=visible.Values.First();
        v.next=visible.Values.Skip(1).First();
        v.visibleRows=visible.Count;
        return v;
    }
    static string Hit(double y) {
        var point=new System.Windows.Point(area.Left+35,area.Top+y);
        AE node=AE.FromPoint(point);
        for(int n=0;node!=null && n<6;n++) {
            if (node.Current.ProcessId!=player.Id) return null;
            if (node.Current.ControlType==ControlType.ListItem && node.Current.Name.StartsWith("ファイル ")) return node.Current.Name.Substring("ファイル ".Length);
            node=TreeWalker.ControlViewWalker.GetParent(node);
        }
        return null;
    }
    static View FastView() {
        View v=new View();
        if(!small) {
            var choice=window.FindFirst(TreeScope.Descendants,new AndCondition(
                new PropertyCondition(AE.ControlTypeProperty,ControlType.ListItem),
                new PropertyCondition(SelectionItemPattern.IsSelectedProperty,true)));
            v.selected=choice==null?null:choice.Current.Name.Substring("ファイル ".Length);
        }
        hitStart=Stopwatch.GetTimestamp();
        v.top=Hit(3);
        hitEnd=Stopwatch.GetTimestamp();
        return v;
    }
    static Bitmap Picture() {
        Require(Foreground(),"wrong window for list");
        var bitmap=new Bitmap(area.Width, area.Height);
        using (var g=Graphics.FromImage(bitmap)) g.CopyFromScreen(area.Left, area.Top, 0, 0, area.Size);
        Require(Foreground(), "foreground changed");
        return bitmap;
    }
    static string WritePicture(Bitmap image, string stage) {
        string file=Path.Combine(output,prefix+"-"+stage+".png");
        using (image) image.Save(file, ImageFormat.Png);
        using (var sha = SHA256.Create()) return BitConverter.ToString(sha.ComputeHash(File.ReadAllBytes(file))).Replace("-","").Substring(0,16);
    }
    static void CheckRows(View v, bool desc) {
        Require((String.CompareOrdinal(v.top,v.next)>0)==desc, "wrong visible order: " + v);
        Require(v.selected==selection || (!small && v.selected==null && (desc ? String.CompareOrdinal(selection,v.top)>0 : String.CompareOrdinal(selection,v.top)<0)),
                "wrong selected row: " + v);
        Verify(files[v.top]);
        if (v.selected != null) Verify(files[v.selected]);
    }
    // This is a separate third launch, after the post-restart JSON was
    // recorded. Wheel only: never select a row to prove it was selected.
    static View Reveal(bool down, Panel expected) {
        var again=Open(down);
        Require(again.top==expected.top.name,"unexpected first row before revealing off-screen selection");
        int x=area.Left+35,y=area.Top+120;
        Require(Foreground() && SetCursorPos(x,y),"wheel point");
        Thread.Sleep(60);
        long p; uint owner;
        Require(Foreground() && GetCursorPos(out p) && GetWindowThreadProcessId(WindowFromPoint(p),out owner)!=0 && owner==player.Id,"unexpected wheel target");
        Input wheel=new Input {mouseData=360, flags=0x0800};
        Require(SendInput(1,new [] {wheel},Marshal.SizeOf(typeof(Input)))==1,"wheel failed");
        View choice=null;
        Wait(delegate { choice=ReadRows(); return choice.selected==selection && choice.selectedHeight>20; }, "selected item after scrolling up");
        Thread.Sleep(200);
        choice=ReadRows();
        Require(choice.selected==selection && choice.selectedHeight>20 && Find("選択 1 件")!=null, "scroll-only selection");
        choice.pixel=WritePicture(Picture(),"reveal");
        Verify(files[choice.selected]);
        Log("wheel-only reveal " + choice + " chosenHeight=" + choice.selectedHeight + " id=" + files[choice.selected].id);
        Close();
        var end=Saved("reveal",down);
        Require(end.selected.id==expected.selected.id,"wheel altered selection");
        return choice;
    }
    static void OwnPoint(int x, int y) {
        Require(Foreground() && SetCursorPos(x,y),"mouse position");
        Thread.Sleep(40);
        long p; uint owner;
        Require(Foreground() && GetCursorPos(out p) && GetWindowThreadProcessId(WindowFromPoint(p),out owner)!=0 && owner==player.Id,"unexpected mouse target");
    }
    static void FreshChoice(bool down, View first) {
        Require(first.top==(down ? "127.mp4" : "000.mp4") && first.selected==null, "not a fresh list");
        int x=area.Left+35, y=area.Top+120;
        OwnPoint(x,y);
        var wheel=new Input {mouseData=-15*120, flags=0x0800};
        Require(SendInput(1,new [] {wheel},Marshal.SizeOf(typeof(Input)))==1,"wheel failed");
        Wait(delegate { return Hit(3)!=null && Hit(3)!=first.top; }, "wheel movement");
        Thread.Sleep(300);
        var moved=ReadRows();
        // Keep the probe point strictly inside a partially visible first row.
        if (moved.firstHeight<=5) {
            wheel.mouseData=120;
            Require(Foreground() && SendInput(1,new [] {wheel},Marshal.SizeOf(typeof(Input)))==1,"fine wheel failed");
            Thread.Sleep(300);
            moved=ReadRows();
        }
        int index=int.Parse(Path.GetFileNameWithoutExtension(moved.top));
        Require(index>=18 && index<=109 && moved.selected==null && Hit(3)==moved.top, "not in the middle " + moved);
        target=moved.top;
        selection=(index+(down ? -4 : 4)).ToString("D3")+".mp4";
        var choice=Find("ファイル "+selection);
        Require(choice!=null && !choice.Current.IsOffscreen,"file to select not visible");
        var box=choice.Current.BoundingRectangle;
        Require(box.Height>=30 && clip.Contains(box.Left+35, box.Top+box.Height/2), "choice out of bounds");
        int cy=(int)(box.Top+box.Height/2);
        OwnPoint(x,cy);
        Require(Hit(cy-area.Top)==selection,"incorrect click target");
        var clicks=new [] {new Input {flags=2},new Input {flags=4}};
        Require(SendInput(2,clicks,Marshal.SizeOf(typeof(Input)))==2,"click failed");
        Wait(delegate { return Find("選択 1 件")!=null && FastView().selected==selection; }, "one selection");
        Log("wheel and single click from " + first + " to " + ReadRows());
    }
    static void Run(string mode, int index, bool descending) {
        chain=mode=="chain";
        prefix=String.Format("{0:D2}-{1}-{2}",index,mode,descending ? "down" : "up");
        Setup(descending);
        time=Stopwatch.StartNew();
        if(mode=="hold") Environment.SetEnvironmentVariable("PANEL_WITHHOLD","1");
        View first=Open(descending,true);
        Environment.SetEnvironmentVariable("PANEL_WITHHOLD",null);
        if (!small) FreshChoice(descending,first);
        Log("initial " + first);
        Thread.Sleep(150);
        var before=ReadRows();
        before.pixel=WritePicture(Picture(),"before");
        Log("before " + before);
        CheckRows(before,descending);
        Require((!small || first.top==target) && before.top==target && before.selected==selection, "fixture didn't start at distinct anchors");
        bool sort=mode!="control";
        bool finalDown=sort ? !descending : descending;
        var button=(InvokePattern)Find(Dir(descending)).GetCurrentPattern(InvokePattern.Pattern);
        if(mode=="fast" || mode=="chain" || mode=="gap") {
            Wait(delegate { var sanity=FastView(); return sanity.top==before.top && sanity.selected==before.selected; },"point check");
        }
        View early=null, last=null;
        string rawPrior=File.ReadAllText(path);
        Panel prior=json.Deserialize<Panel>(rawPrior);
        File.WriteAllText(Path.Combine(output,prefix+"-prior.json"),rawPrior);
        Log("before sort on disk top=" + prior.top + " selected=" + prior.selected);
        time.Restart();
        long started=Stopwatch.GetTimestamp();
        long directionAt=-1;
        if (sort) {
            button.Invoke();
            if (mode=="direct" || mode=="fast" || mode=="chain" || mode=="gap") {
                while (Find(Dir(finalDown))==null) Require(time.ElapsedMilliseconds<2000,"direction timeout");
            } else Wait(delegate { return Find(Dir(finalDown)) != null; }, "direction label");
            directionAt=time.ElapsedMilliseconds;
            if(mode=="hold") {
                Thread.Sleep(90);
                Require(Find("並べ替え中…")!=null, "expected sorting indicator");
            }
        }
        if(mode=="fast" || mode=="chain" || mode=="gap") {
            Wait(delegate { last=FastView(); return last.top!=null; }, "hit on top row");
        } else if(mode!="button" && mode!="direct") {
            early=ReadRows();
            if (mode=="settled" || mode=="drawn") {
                Wait(delegate {
                    last=ReadRows();
                    return (String.CompareOrdinal(last.top,last.next)>0)==finalDown && Find(count+" 件")!=null;
                },"new visible order");
                if(mode=="settled") Thread.Sleep(750);
            }
            last=ReadRows();
        }
        var image=(mode=="direct" || mode=="fast" || mode=="chain" || mode=="gap") ? null : Picture();
        long sampleAt=time.ElapsedMilliseconds;
        View atClose=last;
        if(image!=null) Wait(delegate { atClose=FastView(); return atClose.top!=null; }, "final UIA hit");
        if (mode=="gap") Thread.Sleep(8);
        long closeAt=time.ElapsedMilliseconds;
        Close();
        Log("point at close " + closeAt + "ms " + atClose);
        var pixel=image==null?"-":WritePicture(image,"close");
        Log(String.Format("direction {0}ms, after-button {1}, last UIA {2}, list png at {3}ms {4} ({5})", directionAt, early, last, sampleAt,pixel,pixel=="-"?"unmeasured":pixel==before.pixel?"pre-sort":"other"));
        if (mode=="control" || mode=="drawn" || mode=="settled") CheckRows(last,finalDown);
        if (mode=="hold") CheckRows(last,descending);
        Panel saved=Saved("save",finalDown);
        var trace=Frames("save",atClose,saved,started);
        var restart=Open(finalDown);
        Log("first non-empty UIA on restart " + restart);
        Thread.Sleep(220);
        var stable=ReadRows();
        stable.pixel=WritePicture(Picture(),"restart");
        Log("restart " + stable);
        Close();
        var next=Saved("again",finalDown);
        var againTrace=Frames("restart",null,next,0);
        CheckRows(stable,finalDown);
        View reveal=null;
        if(!small && stable.selectedHeight==0) reveal=Reveal(finalDown,next);
        var record=new { prefix, trace, againTrace, prior, directionAt, sampleAt, closeAt, first, before, early, last, atClose, pixel, saved, restart, stable, next, reveal };
        File.AppendAllText(Path.Combine(output,"results.ndjson"),json.Serialize(record)+"\n");
        Log(String.Format("RESULT pre={0} early={1} lastUIA={2} pixels={3} save={4} firstRestart={5} settled={6} reSave={7} selected={8}/{9}/{10}/{11}",
          before.top,early==null?"-":early.top,last==null?"-":last.top,pixel=="-"?"-":pixel==before.pixel?"old":"changed",saved.top,restart.top,stable.top,next.top,before.selected,saved.selected,restart.selected,next.selected));
        Require(restart.top==stable.top && stable.top==next.top.name, "first view did not persist");
        if (small) Require(stable.top==(sort?other:target) && stable.visibleRows==2, "two-row layout");
        else {
            Require(stable.top==saved.top.name, "unexpected middle restore");
            Require(next.selected.id==saved.selected.id,"changed choice on restart");
        }
        if (mode=="settled" || mode=="drawn" || mode=="control") Require(saved.top.name==last.top,"stable view did not save");
    }
    [MTAThread] static int Main(string[] args) {
        try {
            Require(Environment.GetEnvironmentVariable("RUNNER_ENVIRONMENT")=="github-hosted" && Environment.GetEnvironmentVariable("GITHUB_ACTIONS")=="true","Windows Actions only");
            SetProcessDPIAware();
            exe=args[0]; root=args[1]; kind=args[2]; output=args[3];
            small=kind=="two";
            dir=Path.Combine(root,"合成素材");
            Directory.CreateDirectory(dir);
            count=small?2:128;
            for (int i=0; i<count; ++i) {
                string name=small ? (i==0?"合成 動画.comments.json":"合成 動画.mp4") : i.ToString("D3")+".mp4";
                if (small && i==1) File.Copy(Path.Combine(root,"silent.mp4"),Path.Combine(dir,name));
                else if (small) File.WriteAllText(Path.Combine(dir,name),"[]");
                else File.WriteAllBytes(Path.Combine(dir,name),new byte[i+1]);
                files[name]=Identity(name);
            }
            Require(files.Values.Select(f=>f.id).Distinct().Count()==count,"duplicate identities");
            File.WriteAllText(Path.Combine(output,"file-ids.json"),json.Serialize(files));
            var modes = new [] { "control","hold","fast","drawn","settled" };
            int n=0;
            foreach (string m in modes) for (int i=0;i<2;i++) Run(m,++n,i==0);
            return 0;
        } catch (Exception ex) {
            Console.Error.WriteLine(ex);
            return 1;
        } finally {
            if(player!=null && !player.HasExited) { player.CloseMainWindow(); if(!player.WaitForExit(5000)) player.Kill(); }
        }
    }
}
