"""Post-stage the handoff-only QA delta. All writes are to disposable trees."""
import hashlib, json, pathlib, sys
here = pathlib.Path(__file__).resolve().parent
root = pathlib.Path(sys.argv[1]).resolve()
worker = root / 'worker'
assert not root.is_relative_to(here.parents[3])
def digest(base):
    tree = sorted((f.relative_to(base).as_posix(),f) for f in base.rglob('*') if f.is_file())
    return hashlib.sha256(b''.join(name.encode()+b'\0'+hashlib.sha256(f.read_bytes()).digest() for name,f in tree)).hexdigest()
changes = {'before':digest(worker/'src'),'gui':digest(root/'gui/src')}
assert changes['before']=='23a80da5dae78b2167d737a10acbec6644a2ec435354190ca05e8ac0f34f2771'
assert changes['gui']=='97c5d98f610f782fcedce207b99117c6033c56838b1ec5fd4b3eb08890922be0'

def change(path, src, dst):
    p = worker / 'src' / path
    prior = p.read_text(encoding='utf8')
    assert prior.count(src)==1, (p,src)
    p.write_text(prior.replace(src,dst),encoding='utf8',newline='\n')
    changes[path] = hashlib.sha256(p.read_bytes()).hexdigest()

change('natural/Trace.hpp','inline bool direct=false', 'inline bool rescue=false;\ninline bool direct=false')
change('app/main.cpp','Natural::confirmed=true;', '''Natural::confirmed=true;
    Natural::rescue = qEnvironmentVariable("NICONEON_HELD_RECEIPT") == "one";''')
change('app/main.cpp','Natural::note("startup");','Natural::note("startup"); Natural::note("rescue",int(Natural::rescue));')
change('danmaku/DanmakuController.hpp','bool hasReadyEntryTransfer();',
       'bool hasReadyEntryTransfer();\n    quint64 heldLivePublication();')
change('danmaku/DanmakuController.hpp','quint64 m_transferSerial=0;',
       'quint64 m_publication = 0; // GUI writer, one scalar per controller\n    quint64 m_transferSerial=0;')
change('danmaku/DanmakuController.cpp','m_pendingSpriteUploads.append(std::move(image));',
       'm_pendingSpriteUploads.append(std::move(image));\n                ++m_publication;')
change('danmaku/DanmakuController.cpp','m_pendingSpriteUploads.append(std::move(upload)); }',
       'm_pendingSpriteUploads.append(std::move(upload)); }\n    ++m_publication;')
change('danmaku/DanmakuController.cpp','bool DanmakuController::hasReadyEntryTransfer() {',
       '''// Called on the GUI thread after animation, never from the render thread.
quint64 DanmakuController::heldLivePublication() {
    Q_ASSERT(thread()==QThread::currentThread());
    if (!m_publication || m_stoppingRaster)
        return 0;
    std::unique_lock lock(m_pendingSpriteUploadsMutex, std::try_to_lock);
    if (lock) {
        for (const auto &image : std::as_const(m_pendingSpriteUploads))
            if (m_activeSpriteReferences.contains(image.spriteId))
                return m_publication;
    }
    return 0;
}

bool DanmakuController::hasReadyEntryTransfer() {''')
change('danmaku/DanmakuRenderNodeItem.hpp','quint64 m_controllerBinding = 1;',
       'quint64 m_scheduledPublication = 0;\n    quint64 m_controllerBinding = 1;')
change('danmaku/DanmakuRenderNodeItem.cpp','++m_controllerBinding;',
       'm_scheduledPublication = 0;\n    ++m_controllerBinding;')
change('danmaku/DanmakuRenderNodeItem.cpp','disconnect(m_beforeGuiSyncConnection);',
       'm_scheduledPublication = 0;\n    disconnect(m_beforeGuiSyncConnection);')
change('danmaku/DanmakuRenderNodeItem.cpp','if (claimed || ready)\n                update();',
       '''bool request = claimed || ready;
            if (Natural::rescue && width() > 0 && height() > 0) {
                // A queued completion or an earlier pull may already have
                // claimed the result. Request sync once per live publication
                // and binding. The normal queued notification stays intact.
                const auto held = m_controller->heldLivePublication();
                if (held && held != m_scheduledPublication) {
                    m_scheduledPublication = held;
                    Natural::note("heldPulse",int(held),int(request));
                    request = true;
                }
            }
            if (request)
                update();''')

# Reuse the existing render control setup, real QPA/runtime attestations and scene graph.
test = (worker / 'tests/e2e/rendernode_alignment_e2e.cpp').read_text(encoding='utf8')
attest = (here.parents[1] / 'native-ink/surface.inc').read_text(encoding='utf8').split('void RenderNodeAlignmentE2E::desktopInk_data')[0]
setup = test.split('void RenderNodeAlignmentE2E::windowInk() {')[1].split('    QVERIFY(attestGl(&context));')[0]
setup = setup[setup.index('    qputenv'):].replace('640, 256','1012, 610')
setup = setup[:setup.index('    if (!context.create())')]+'    QVERIFY(context.create());\n'+setup[setup.index('    QOffscreenSurface'):]
source = ('#include <QOpenGLFunctions>\n' + test[test.index('#include'):test.index('namespace {')] + attest +
          test[test.index('class BackgroundItem'):test.index('QVariantMap atlasComment')] +
          (here / 'probe.inc').read_text(encoding='utf8').replace('    // INSERT_GL_SETUP',setup))
for tree in ('gui','worker'):
    p = root/tree/'tests/unit/fault_test.cpp'
    p.write_text('#define FAULT_WORKER '+str(int(tree=='worker'))+'\n'+source,encoding='utf8',newline='\n')
    changes[tree+'-probe'] = hashlib.sha256(p.read_bytes()).hexdigest()
    with (root/tree/'cmake/Tests.cmake').open('a',encoding='utf8') as out:
        out.write('\nniconeon_test(fault_test tests/unit/fault_test.cpp niconeon_render niconeon_domain)\n')
changes['held']=digest(worker/'src')
assert changes['held']=='938cc4bded0982d1ceab4f12ec1dd2594a11cd30e0658c75572f11176e79b984'
import opening
opening.apply(change,worker)
changes['after']=digest(worker/'src')
changes['contracts']=hashlib.sha256((worker/'tests/unit/early_contract_test.cpp').read_bytes()).hexdigest()
(root/'fault.json').write_text(json.dumps(changes,indent=2),encoding='utf8')

run = (root/'run.ps1').read_text(encoding='utf8')
assert run.count("'worker.exe'")==2
run=run.replace("'worker.exe'", "'worker.exe','fault-gui.exe','fault-worker.exe'")
run=run.replace("'original.json'", "'original.json','fault.json','fixed.json','drift.json','qualify.py'")
lo,hi=run.index("    $arms = @("),run.index("} finally {")
run=run[:lo]+"""    $probes = @('fault-gui','fault-worker')
    if ($Reverse) { [array]::Reverse($probes) }
    foreach ($probe in $probes) { Run-Arm $probe 'unit' 'unit' }
    $entryOrder='entry'
    $out=$results
    $arms=@('prior','one')
    if ($Reverse) { [array]::Reverse($arms) }
    foreach ($name in $arms) { New-Item -ItemType Directory -Path "$out/$name" | Out-Null }
    # Matched stale-sample opportunity with handoff on in both arms.
    foreach ($case in 'late-lead-timing','late-lead-pixels') {
        $scenario,$arm,$sample=$case.Split('-')
        foreach ($policy in $arms) {
            $results=Join-Path $out $policy
            Run-Arm $arm $scenario $sample
        }
        [array]::Reverse($arms)
    }
    $results=$out
"""+run[hi:]
run=run.replace('Run dense.py','Run qualify.py')
child=(root/'child.ps1').read_text(encoding='utf8')
child=child.replace("$child.Environment['NICONEON_ENTRY_ORDER']", """$child.Environment['NICONEON_QA_DEVICE']=$(if ($Hosted) { 'hosted' } else { 'intel' })
if ($Sample -ne 'unit') {
    $child.Environment['NICONEON_HELD_RECEIPT']='one'
    if ($policy -eq 'one') { $child.Environment['NICONEON_OPENING']='window' }
}
$child.Environment['NICONEON_ENTRY_ORDER']""")
child=child.replace("SKIP |Totals:)'",r"SKIP |Totals:|QINFO +: [^ ]+ (FAULT_JSON|NATIVE_GL) \{)'")
for name,src in [('run.ps1',run),('child.ps1',child)]:
    (root/name).write_bytes(src.encode('utf8'))
