"""Add a synchronous, opportunistic consumer to isolated builds of c9e6d389."""
from pathlib import Path
import hashlib
import json
import sys

base = Path(sys.argv[1]).resolve()
here = Path(__file__).resolve().parent
assert not base.is_relative_to(here.parents[3])
gui, worker = base/'gui/src', base/'worker/src'
src, ref = worker/'danmaku', gui/'danmaku'


def digest(root):
    files = sorted((f.relative_to(root).as_posix(), f) for f in root.rglob('*') if f.is_file())
    return hashlib.sha256(b''.join(name.encode()+b'\0'+hashlib.sha256(f.read_bytes()).digest()
                                   for name, f in files)).hexdigest()


def change(target, old, new):
    file = src/('Danmaku'+target) if isinstance(target, str) else target
    text = file.read_text(encoding='utf8')
    assert text.count(old) == 1, (target, old)
    file.write_bytes(text.replace(old, new).encode())


def section(name, a, b):
    text = (ref/('Danmaku'+name)).read_text(encoding='utf8')
    return text[text.index(a):text.index(b, text.index(a))]


info = dict(qa_parent='c9e6d389c30930f011b705567664020454281258',
            main='03c080b5b08caac9446f4648b16967850efe7db4',
            prior=digest(worker), reference=digest(gui))
assert info['prior'] == '18d1248e4051f9a63a1cb317c36b16ddd9955ae6657aeb634a2f210b172bf738'
assert info['reference'] == '97c5d98f610f782fcedce207b99117c6033c56838b1ec5fd4b3eb08890922be0'

# Import the GUI priority, receipt, culling/replay and paint implementations
# verbatim. The only substitution in the selection loop is its bake call.
ctrl = section('Controller.cpp', 'bool DanmakuController::promotePendingExitRasters(',
               'DanmakuWorkerRowState DanmakuController::buildWorkerRowState')
cache = section('TextSpriteCache.cpp', 'QVector<DanmakuSpriteUpload> DanmakuTextSpriteCache::rasterizePendingSprites(',
                'int DanmakuTextSpriteCache::widthMeasurementCountForTesting()')
paint = section('TextSpriteCache.cpp', 'QImage DanmakuTextSpriteCache::rasterizeSprite(', 'size_t qHash(')
info['selection'] = hashlib.sha256((ctrl+cache+paint).encode()).hexdigest()
ctrl = ctrl.replace('promotePendingExitRasters', 'promoteNow').replace('rasterizePendingSpritesWithinBudget', 'deliverNow')
ctrl = ctrl.replace('m_textSpriteCache.rasterizePendingSprites(', 'm_textSpriteCache.paintNow(')
cache = cache.replace('::rasterizePendingSprites(', '::paintNow(').replace(
    'auto upload = bakeSprite(id, *raster, pixelSize, dpr);',
    '''const auto start = Natural::now();
        auto upload = m_claimed.take(id);
        const bool reuse = !upload.image.isNull();
        if (!reuse) {
            const auto &key = raster->key;
            upload = {id, QSize(raster->widthEstimate, DanmakuRenderStyle::kItemHeightPx),
                      pixelSize.isEmpty() ? QImage{} :
                         rasterizeSprite(key.text, key.fontPixelSize, raster->widthEstimate, pixelSize, dpr)};
        } else {
            ++m_imageHits;
        }
        Natural::note("bakeChoice",int(id),int(reuse),Natural::now()-start,upload.image.sizeInBytes(),
                      int(QThread::currentThread()==qApp->thread()));''')
assert 'bakeChoice' in cache and 'paintNow(' in ctrl
change('TextSpriteCache.hpp', '    QHash<WidthKey, int> m_widthCache;', '''    friend class DanmakuController;
    QHash<DanmakuSpriteId, DanmakuSpriteUpload> m_claimed;
    int m_imageHits=0;
    bool m_acceptPrepared=false;
    QVector<DanmakuSpriteUpload> paintNow(int, qint64, const RasterPriorities &);
    QImage rasterizeSprite(const QString &, int, int, const QSize &, qreal) const;
    QHash<WidthKey, int> m_widthCache;''')
change('TextSpriteCache.cpp', '    m_widthCache.clear();', '    m_claimed.clear();\n    m_widthCache.clear();')
change('TextSpriteCache.cpp', '            m_widthCache.insert(widthKey, width);',
       '''            if (m_acceptPrepared) {
                auto assigned=*ready; // implicitly shared. GUI owns the only mutable handle.
                assigned.spriteId=id;
                m_claimed.insert(id,std::move(assigned));
            }
            m_widthCache.insert(widthKey, width);''')
change('TextSpriteCache.cpp','            ready->logicalSize.height() == DanmakuRenderStyle::kItemHeightPx &&',
       '''            ready->image.format() == QImage::Format_RGBA8888_Premultiplied &&
            ready->image.sizeInBytes() <= 512*1024 &&
            ready->logicalSize.height() == DanmakuRenderStyle::kItemHeightPx &&''')
with (src/'DanmakuTextSpriteCache.cpp').open('a', encoding='utf8') as f:
    f.write('\n#include <QCoreApplication>\n#include <QThread>\n'+cache+paint)
with (src/'DanmakuController.cpp').open('a', encoding='utf8') as f:
    f.write('\n'+ctrl)
change('Controller.hpp','    bool m_useClaimedWidth = false;', '''    bool deliverNow();
    bool promoteNow(const DanmakuTextSpriteCache::RasterPriorities &priorities);
    bool m_syncOwner=false;
    bool m_useClaimedWidth = false;''')
change('Controller.cpp', '#include <QDateTime>', '#include <QDateTime>\n#include <QGuiApplication>')
change('Controller.cpp','    if (m_asyncRaster && qEnvironmentVariableIsSet("NICONEON_QA_WIDTH"))',
       '''    const auto policy=qEnvironmentVariable("NICONEON_QA_HYBRID");
    if (m_asyncRaster && (policy=="discard" || policy=="reuse")) {
        if (QGuiApplication::platformName()!="windows")
            qFatal("Hybrid test requires the packaged Windows QPA");
        m_syncOwner=true;
        m_useClaimedWidth=policy=="reuse";
        connect(qGuiApp,&QGuiApplication::fontDatabaseChanged,this,[this]{cancelSpriteRaster();});
    }
    if (m_asyncRaster && qEnvironmentVariableIsSet("NICONEON_QA_WIDTH"))''')
change('Controller.cpp','int DanmakuController::prepareConfirmed(const QVariantList &batch) {',
       '''int DanmakuController::prepareConfirmed(const QVariantList &batch) {
    if (m_syncOwner)
        return -4; // no speculative issue on the admission path''')
change('Controller.cpp', '    if (hint.rows && recipes.size()==kSpriteRasterBudgetPerFrame',
       '    if (!m_syncOwner && hint.rows && recipes.size()==kSpriteRasterBudgetPerFrame')
change('Controller.cpp', '    bool rankEntry = rankedSize &&', '    bool rankEntry = !m_syncOwner && rankedSize &&')
change('Controller.cpp', '    // A media clock step can cross the entire preview interval.',
       '''    if (m_syncOwner) {
        // Only the GUI can acquire a completed slot. No retries during
        // registration. A late result retains the slot until acknowledged.
        collectReadySpriteRaster();
        if (m_previewBusy) {
            Natural::note("forfeit",int(m_previewTexts.size()));
            cancelSpriteRaster();
        }
        m_validateRestore=false;
        m_textSpriteCache.m_acceptPrepared=m_useClaimedWidth;
        Natural::note("decision",int(m_previewImages.size()),m_useClaimedWidth,
                      double(m_widthGeneration),double(m_rasterGeneration));
    }
    // A media clock step can cross the entire preview interval.''')
change('Controller.cpp', '    if (!appendedAny && m_validateRestore)',
       '''    if (m_syncOwner) {
        m_textSpriteCache.m_acceptPrepared=false;
        expirePreview(); // drop unused pixels before the synchronous batch
    }
    if (!appendedAny && m_validateRestore)''')
change('Controller.cpp', '        syncWorkerRows(appendedRows);\n    }',
       '''        syncWorkerRows(appendedRows);
    }
    if (m_syncOwner) {
        m_previewHits=m_textSpriteCache.m_imageHits;
        m_textSpriteCache.m_claimed.clear();
    }''')
change('Controller.cpp', '    const bool preview = std::exchange(m_previewBusy, false);',
       '''    const bool preview = std::exchange(m_previewBusy, false);
    if (m_syncOwner) {
        if (!preview || !m_paintingSpriteIds.isEmpty() || !m_admittedPreview.isEmpty())
            qFatal("unexpected real worker request");
        uploadsLock.unlock();
        if (result->generation==m_rasterGeneration && m_widthGeneration==m_rasterGeneration &&
            !m_previewTexts.isEmpty() && result->uploads.size()<=m_previewTexts.size())
            m_previewImages=std::move(result->uploads);
        else
            Natural::note("discardStale",int(result->uploads.size()));
        return false;
    }''')
change('Controller.cpp','    if (m_asyncRaster && !m_paintingSpriteIds.isEmpty()) {',
       '''    if (m_syncOwner)
        return deliverNow();
    if (m_asyncRaster && !m_paintingSpriteIds.isEmpty()) {''')
change('RasterWorker.cpp', '            result.uploads.append(DanmakuTextSpriteCache::paint(recipe));',
       '''            const auto paintStart=Natural::now();
            result.uploads.append(DanmakuTextSpriteCache::paint(recipe));
            Natural::note("specBake",int(result.uploads.size()),int(preview),Natural::now()-paintStart,
                          result.uploads.last().image.sizeInBytes(),int(QThread::currentThread()==this));''')
change(ref/'DanmakuTextSpriteCache.cpp', '        auto upload = bakeSprite(id, *raster, pixelSize, dpr);',
       '''        const auto start=Natural::now();
        auto upload = bakeSprite(id, *raster, pixelSize, dpr);
        Natural::note("bakeChoice",int(id),0,Natural::now()-start,upload.image.sizeInBytes(),
                      int(QThread::currentThread()==qApp->thread()));''')
change(ref/'DanmakuTextSpriteCache.cpp', '#include "natural/Trace.hpp"',
       '#include "natural/Trace.hpp"\n#include <QCoreApplication>\n#include <QThread>')

# Keep all advisory scheduling and renderer side effects disabled on a
# synchronous miss. The preceding async controls retain their old behavior.
change('Controller.hpp', '    quint64 heldLivePublication();',
       '    bool synchronousOwner() const {return m_syncOwner;}\n    quint64 heldLivePublication();')
change('RenderNodeItem.cpp','            const bool claimed=m_controller->collectReadySpriteRaster();',
       '            if (m_controller->synchronousOwner()) return;\n            const bool claimed=m_controller->collectReadySpriteRaster();')
change('Controller.cpp', '    m_previewFont.setPixelSize(DanmakuRenderStyle::kTextPixelSize);',
       '''    m_previewFont.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
    if (m_syncOwner && qEnvironmentVariableIsSet("NICONEON_QA_OLD_STYLE"))
        m_previewFont.setPixelSize(m_previewFont.pixelSize()+1);''')

# Same native render/pose fixture. A worker-only barrier creates an in-flight
# negative control without a GUI wait. No process clocks used as deadlines.
for side in (gui,worker):
    driver=side.parent/'tests/unit/width_test.cpp'
    change(driver, '#include <QTest>', '#include <QTest>\n#include <QSemaphore>')
    change(driver,'        Natural::rescue=true;', '        Natural::rescue=false;')
    change(driver,'        niconeon::rankSameTimeEntry=true;', '        niconeon::rankSameTimeEntry=false;')
    change(driver,'''        DanmakuController c(nullptr,[&] { if (QThread::currentThread()==qApp->thread()) guiPaint=true; });
        c.m_useClaimedWidth=arm.startsWith("ink-width-");''', '''        QSemaphore release;
        DanmakuController c(nullptr,[&] {
            if (QThread::currentThread()==qApp->thread()) guiPaint=true;
            if (scene=="busy") {
                Natural::note("hold");
                if (!release.tryAcquire(1,10000)) Natural::invalid=true;
            }
        });
        const auto rescue=qScopeGuard([&]{release.release(16);});
        QVERIFY(c.m_syncOwner);
        QCOMPARE(c.m_useClaimedWidth,arm.startsWith("ink-reuse-"));''')
    change(driver, '            if (scene=="mixed") c.prepareUpcoming(keys);',
           '''            if (scene=="suffix") keys.removeFirst();
            if (scene=="mixed" || scene=="suffix") c.prepareUpcoming(keys);''')
    change(driver, '        if (scene=="revoked")\n            c.resetForSeek();\n        else if (scene!="mixed")',
           '''        if (scene=="dpr") {
            c.setRenderDevicePixelRatio(1.25);
            c.setRenderDevicePixelRatio(1.);
            c.resetForSeek();
        } else if (scene=="revoked")
            c.resetForSeek();
        else if (scene!="mixed" && scene!="suffix")''')
    change(driver,'        if (scene!="mixed") c.resetForSeek();',
           '''        if (scene=="dpr") {
            c.setRenderDevicePixelRatio(1.25);
            c.setRenderDevicePixelRatio(1.);
        }
        if (scene!="mixed" && scene!="suffix") c.resetForSeek();''')
    change(driver,'        claimKeys=c.prepareConfirmed(batch);','''        claimKeys=c.prepareConfirmed(batch);
        QCOMPARE(claimKeys,-4);''')
    change(driver,'            const auto rb=marker();','''            const auto rb=marker();
#if FAULT_WORKER
            if (!j && scene=="busy") { Natural::note("unhold"); release.release(16); }
#endif''')
    change(driver,'        hit=int(c.m_previewHits);','''        hit=int(c.m_previewHits);
        QVERIFY(c.m_previewImages.isEmpty() && c.m_previewTexts.isEmpty() && c.m_paintingSpriteIds.isEmpty());''')
    change(driver,'arm=="ink-width-revoked"','arm=="ink-reuse-revoked"')
    change(driver,'{"teardown",stopped.delta(done)}','{"teardown",stopped.delta(done)},{"settled",stopped.delta(start)}')
    info[side.parent.name+'-driver']=hashlib.sha256(driver.read_bytes()).hexdigest()
    # A process total from app entry through playback. Never poll host processes.
    app=side/'app/main.cpp'
    change(app,'namespace Natural {', '''#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <psapi.h>
#endif
namespace Natural {
void resources(int phase) {
#ifdef Q_OS_WIN
    FILETIME c{},e{},k{},u{};
    const auto ns=[](FILETIME t){return double(((quint64(t.dwHighDateTime)<<32)|t.dwLowDateTime)*100);};
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (!GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u) ||
        !GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m)))
        qFatal("missing process counters");
    note("cost",phase,0,ns(k)+ns(u),m.PrivateUsage,m.WorkingSetSize,m.PeakWorkingSetSize);
#endif
}''')
    for phase,mark in enumerate(['Natural::note("startup");','note("releaseFetch",pos);','note("seek",pos);',
                                 'note("end",pos,int(controller.totalComments()),player->durationMs());']):
        change(app,mark,mark+' Natural::resources('+str(phase)+');')
    change(app,'    measuring.store(false);','    resources(4);\n    measuring.store(false);')
    with (side.parent/'cmake/Tests.cmake').open('a', encoding='utf8') as f:
        f.write('if(WIN32 AND TARGET niconeon)\n  target_link_libraries(niconeon PRIVATE psapi)\nendif()\n')
    info[side.parent.name]=digest(side)
(base/'hybrid.json').write_text(json.dumps(info,indent=2),encoding='utf8')

run=base/'run.ps1'
body=run.read_text(encoding='utf8').replace("'width-gui.exe',", "'gui.exe','width-gui.exe',")
body=body.replace("'width.json',", "'hybrid.json','hybrid.py','width.json',")
a=body.index("    $order=@(")
b=body.index("    foreach ($probe in 'direct'",a)
body=body[:a]+"""    $out=$results
    $entryOrder='fifo'
    $policy='one'
    foreach ($pass in 0,1) {
        $results=(New-Item -ItemType Directory -Path "$out/fixed-$pass").FullName
        $order=@('gui','discard','reuse')
        if ([bool]$Reverse -xor [bool]$pass) { [array]::Reverse($order) }
        foreach ($scene in 'known','mixed','unknown','seek','cancel','revoked','drift','suffix','dpr','style','busy') {
            foreach ($probe in $order) { Run-Arm "ink-$probe-$scene" $scene 'unit' }
            [array]::Reverse($order)
        }
    }
    $arms=@('gui','lead')
    if ($Reverse) { [array]::Reverse($arms) }
    foreach ($pass in 0,1) {
        $results=(New-Item -ItemType Directory -Path "$out/play-$pass").FullName
        foreach ($scenarioName in 'fresh','late') {
            foreach ($sampleName in 'timing','pixels') {
                foreach ($choice in $arms) {
                    Run-Arm $choice $scenarioName $sampleName
                }
                [array]::Reverse($arms)
            }
        }
        [array]::Reverse($arms)
    }
    $results=$out
"""+body[b:]
run.write_bytes(body.replace('Width observations','Hybrid observations').replace('Run width.py','Run hybrid.py').encode())
child=base/'child.ps1'
change(child,"elseif ($Sample -ne 'unit') { 'worker.exe' }",
       "elseif ($Arm -eq 'gui') { 'gui.exe' } elseif ($Sample -ne 'unit') { 'worker.exe' }")
change(child,'''    $child.Environment['NICONEON_HELD_RECEIPT']='one'
    $child.Environment['NICONEON_QA_WIDTH']=$(if ($choice -eq 'width') { 'claimed' } else { 'images' })''',
       '''    if ($Arm -eq 'lead') {
        $child.Environment['NICONEON_QA_WIDTH']='hybrid'
        $child.Environment['NICONEON_QA_HYBRID']='reuse'
    }''')
change(child,'''$child.Environment['NICONEON_ENTRY_ORDER']=$entryOrder''',
       '''if ($Arm -like 'ink-reuse-*') { $child.Environment['NICONEON_QA_HYBRID']='reuse' }
if ($Arm -like 'ink-discard-*') { $child.Environment['NICONEON_QA_HYBRID']='discard' }
if ($Scenario -eq 'style') { $child.Environment['NICONEON_QA_OLD_STYLE']='1' }
$child.Environment['NICONEON_ENTRY_ORDER']=$entryOrder''')
