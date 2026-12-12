"""Apply only after 2c3dc610. Isolated test build, no app enablement."""
from pathlib import Path
import hashlib, json, sys
here = Path(__file__).resolve().parent
base = Path(sys.argv[1]).resolve()
assert not base.is_relative_to(here.parents[3])
src = base/'worker/src/danmaku'
def digest(base):
    files = sorted((f.relative_to(base).as_posix(),f) for f in base.rglob('*') if f.is_file())
    return hashlib.sha256(b''.join(name.encode()+b'\0'+hashlib.sha256(f.read_bytes()).digest() for name,f in files)).hexdigest()
info = dict(worker=digest(src.parent),gui=digest(base/'gui/src'))
assert info['worker']=='1c2e5d2bdea1f70ee3a7ac94096d6343f891230d675557560b4e3cd74621f819'
assert info['gui']=='97c5d98f610f782fcedce207b99117c6033c56838b1ec5fd4b3eb08890922be0'
(src/'FirstDraw.hpp').write_bytes((here/'FirstDraw.hpp').read_bytes())

def sub(name,old,new):
    file=src/('Danmaku'+name)
    body=file.read_text(encoding='utf8')
    assert body.count(old)==1,(name,old)
    file.write_bytes(body.replace(old,new).encode())

sub('RasterWorker.hpp','#include <QMutex>', '#include "danmaku/FirstDraw.hpp"\n#include <QMutex>')
sub('RasterWorker.hpp','qint64 previewBytes = 0);','qint64 previewBytes = 0, std::shared_ptr<FirstDraw> offer = {});')
sub('RasterWorker.hpp','        qint64 previewBytes;', '        qint64 previewBytes;\n        std::shared_ptr<FirstDraw> offer;')
sub('RasterWorker.cpp','qint64 previewBytes) {','qint64 previewBytes, std::shared_ptr<FirstDraw> offer) {')
sub('RasterWorker.cpp','std::move(recipes), previewBytes});','std::move(recipes), previewBytes, std::move(offer)});')
sub('RasterWorker.cpp','            m_result.emplace(std::move(result));','''            if (work.offer) {
                const auto t=Natural::now();
                const bool ok=work.offer->publish(result.uploads);
                Natural::note("cutPublish",ok,0,Natural::now()-t);
            }
            m_result.emplace(std::move(result));''')

sub('Controller.hpp','quint64 *ticket=nullptr);','quint64 *ticket=nullptr, FirstDrawTicket *cut=nullptr);')
sub('Controller.hpp','    bool m_asyncRaster = false;', '''    // Enabled only by the dedicated driver for one confirmed issue.
    std::shared_ptr<FirstDraw> m_trial;
    FirstDrawTicket m_cut;
    bool m_asyncRaster = false;''')
sub('Controller.cpp','quint64 consumerId,quint64 *ticket) {','quint64 consumerId,quint64 *ticket, FirstDrawTicket *cut) {')
sub('Controller.cpp','    m_observedSpriteConsumerId = consumerId;', '''    m_observedSpriteConsumerId = consumerId;
    if (cut && m_cut.offer && m_cut.admission.consumer==consumerId && m_cut.admission.count &&
        m_pendingSpriteUploads.isEmpty() && m_receivedSpriteUploads.isEmpty()) {
        // Only this already-scheduled sync may carry the ticket.
        *cut=m_cut;
        m_cut.admission.count=0;
    }''')
sub('Controller.cpp','int DanmakuController::prepareConfirmed(const QVariantList &batch) {',"""int DanmakuController::prepareConfirmed(const QVariantList &batch) {
    auto trial=std::exchange(m_trial,{});""")
sub('Controller.cpp','    prepareUpcoming(texts);\n    return m_previewBusy', '''    m_cut.offer=std::move(trial);
    prepareUpcoming(texts);
    if (!m_previewBusy)
        m_cut={};
    return m_previewBusy''')
sub('Controller.cpp','std::move(recipes), kSpriteUploadBudgetBytesPerFrame);',
    'std::move(recipes), kSpriteUploadBudgetBytesPerFrame,m_cut.offer);')
sub('Controller.cpp','void DanmakuController::cancelSpriteRaster() {','''void DanmakuController::cancelSpriteRaster() {
    m_trial.reset();
    if (m_cut.offer) {
        const auto accepted=m_cut.offer->close();
        if (accepted) {
            for (const auto &r:std::as_const(m_admittedPreview))
                m_textSpriteCache.recordDrawReceipt(r.id,accepted);
            Natural::note("cutReset",int(m_admittedPreview.size()));
        }
    }
    m_cut={};''')
sub('Controller.cpp','        syncWorkerRows(appendedRows);','''        if (m_cut.offer && !m_cut.admission.consumer) {
            const auto t=Natural::now();
            const int n=int(m_admittedPreview.size());
            // No partial prefix, split, unknown font or unbound consumer.
            // prepareConfirmed already validated <=8 strings, <=128 UTF-16 units each.
            if (n>0 && n<=FirstDraw::kMax && n==m_previewTexts.size() &&
                n==m_paintingSpriteIds.size() && !m_splitLeader.load() &&
                m_textSpriteCache.spriteConsumer() && appendedRows.size()<=FirstDraw::kMax) {
                auto &a=m_cut.admission;
                a.consumer=m_textSpriteCache.spriteConsumer();
                for (const auto &r:std::as_const(m_admittedPreview)) {
                    const int index=int(m_previewTexts.indexOf(r.text));
                    if (index<0 || r.font!=m_previewFont)
                        break;
                    a.keys[a.count++]={r.id,index,{r.logicalSize,r.pixelSize,r.dpr}};
                }
                if (a.count!=n)
                    a.count=0;
            }
            Natural::note("cutMap",m_cut.admission.count,0,Natural::now()-t);
        }
        syncWorkerRows(appendedRows);''')
sub('Controller.cpp','    Natural::note("claim",int(result->uploads.size()),acknowledgeWake);','''    quint64 accepted=0;
    if (m_cut.offer) {
        const auto t=Natural::now();
        accepted=m_cut.offer->close();
        m_cut={};
        Natural::note("cutClose",int(accepted!=0),0,Natural::now()-t);
    }
    Natural::note("claim",int(result->uploads.size()),acknowledgeWake);''')
sub('Controller.cpp','    if (result->uploads.isEmpty())\n        return false;','''    if (result->uploads.isEmpty())
        return false;
    if (accepted) {
        // Same validated paint, accepted by the specified consumer exactly
        // once. Adopt its receipt on the GUI, never expose it a second time.
        const auto t=Natural::now();
        const bool rebound=m_observedSpriteConsumerId!=accepted;
        uploadsLock.unlock();
        for (const auto &u:std::as_const(result->uploads)) {
            m_textSpriteCache.markDelivered(u.spriteId,accepted);
            if (rebound && m_activeSpriteReferences.contains(u.spriteId))
                m_textSpriteCache.requestRaster(u.spriteId);
        }
        Natural::note("cutAck",int(result->uploads.size()),rebound,Natural::now()-t);
        if (rebound || revisit) {
            if (acknowledgeWake)
                rasterizePendingSpritesWithinBudget();
            else
                m_retryPreviewWake=true;
        }
        return false;
    }''')
sub('RenderNodeItem.cpp','        m_frameSnapshot.reset();','        m_drawCut={};\n        m_frameSnapshot.reset();')
sub('RenderNodeItem.cpp','    void setFrame(const DanmakuRenderFrameConstPtr &frame,','''    FirstDrawTicket m_drawCut;
    void setFrame(const DanmakuRenderFrameConstPtr &frame,''')
sub('RenderNodeItem.cpp','        m_perfInstanceTotal += instances.size();','''        m_perfInstanceTotal += instances.size();
        if (m_drawCut.offer) {
            const auto &a=m_drawCut.admission;
            bool ok=m_runtimeBackend==DanmakuRendererBackend::Atlas && !m_atlasInstancingUnsupported &&
                uploads.isEmpty() && instances.size()<=FirstDraw::kMax && !instances.isEmpty();
            unsigned seen=0;
            if (ok) {
                for (const auto &i:instances) {
                    bool found=false;
                    for (int j=0;j<a.count;++j)
                        if (i.spriteId==a.keys[j].sprite && a.keys[j].expected.dpr==m_devicePixelRatio) {
                            seen |= 1u << j;
                            found=true;
                        }
                    ok=ok && found && !m_sprites.contains(i.spriteId);
                }
            }
            if (!ok || seen!=(1u<<a.count)-1)
                m_drawCut={};
        }
        applyFrameUploads(uploads);
    }

    void applyFrameUploads(const QVector<DanmakuSpriteUpload> &uploads) {
        const auto &instances=currentInstances();''')
sub('RenderNodeItem.cpp','        int drawCallsThisFrame = 0;', '''        if (auto cut=std::exchange(m_drawCut,{});cut.offer) {
            const auto t=Natural::now();
            QVector<DanmakuSpriteUpload> uploads;
            const bool got=cut.offer->take(cut.admission,m_spriteConsumerId,uploads);
            const auto end=Natural::now();
            Natural::note("cutTake",int(got),int(uploads.size()),end-t);
            if (got) {
                applyFrameUploads(uploads);
                Natural::note("cutAtlas",int(uploads.size()),0,Natural::now()-end);
            }
        }
        int drawCallsThisFrame = 0;''')
sub('RenderNodeItem.cpp','    const auto consumerId = node->bindController(binding);','''    const auto consumerId = node->bindController(binding);
    node->m_drawCut={};''')
sub('RenderNodeItem.cpp','takePendingSpriteUploads(consumerId,&ticket);','takePendingSpriteUploads(consumerId,&ticket,&node->m_drawCut);')
sub('TextSpriteCache.hpp','    void cancelPaint(DanmakuSpriteId id);',"""    void cancelPaint(DanmakuSpriteId id);
    void recordDrawReceipt(DanmakuSpriteId id,quint64 consumer);""")
sub('TextSpriteCache.cpp','void DanmakuTextSpriteCache::cancelPaint(DanmakuSpriteId id) {',"""void DanmakuTextSpriteCache::recordDrawReceipt(DanmakuSpriteId id,quint64 consumer) {
    auto r=m_rasters.find(id);
    if (consumer && r!=m_rasters.end() && r->state==RasterState::Painting) {
        r->state=RasterState::Delivered;
        r->deliveredTo=consumer;
    }
}

void DanmakuTextSpriteCache::cancelPaint(DanmakuSpriteId id) {""")
info['trial']=digest(src.parent)

for arm in ('worker','gui'):
    unit=base/arm/'tests/unit'
    old=(unit/'fault_test.cpp').read_text(encoding='utf8')
    prelude=old.split('#include "natural/Trace.hpp"')[0]
    setup=old[old.index('    qputenv'):old.index('        QVERIFY(attestGl(&context));')]
    main=old[old.index('int main(int argc'):].replace('fault_test.moc','draw_test.moc')
    file=unit/'draw_test.cpp'
    case=(here/'moving.inc').read_text(encoding='utf8').replace('    // INSERT_GL_SETUP',setup)
    file.write_bytes((prelude+case+main).encode())
    info[arm+'-driver']=hashlib.sha256(file.read_bytes()).hexdigest()
    with (base/arm/'cmake/Tests.cmake').open('a',encoding='utf8') as f:
        f.write('\nniconeon_test(draw_test tests/unit/draw_test.cpp niconeon_render niconeon_domain)\n')
(base/'draw.json').write_text(json.dumps(info,indent=2),encoding='utf8')

# Reuse the existing private Windows runner. No live video replay for this
# deterministic-only contrast. The predecessor's real QML evidence is frozen.
run=(base/'run.ps1').read_text(encoding='utf8')
run=run.replace("'worker.exe',","'draw-gui.exe','draw-worker.exe',")
run=run.replace("'media/sm90001.mp4',","'draw.json','draw.py','archived.json',")
run=run[:run.index("$clip = Join-Path")]+"$clip = ''\n"+run[run.index(". \"$kit/child.ps1\""):]
lo,hi=run.index("    $entryOrder='entry'"),run.index("} finally {")
run=run[:lo]+"""    $order=@('draw-gui','draw-async','draw-ticket')
    if ($Reverse) { [array]::Reverse($order) }
    foreach ($probe in $order) { Run-Arm $probe 'unit' 'unit' }
"""+run[hi:]
run=run.replace('Natural observations','Draw observations').replace('Run qualify.py','Run draw.py')
child=(base/'child.ps1').read_text(encoding='utf8')
child=child.replace('FAULT_JSON|NATIVE_GL','DRAW_JSON|FAULT_JSON|NATIVE_GL')
child=child.replace('if ($Sample -eq \'unit\') { "$Arm.exe" } else { \'worker.exe\' }',
    '''if ($Arm -in 'draw-async','draw-ticket') { 'draw-worker.exe' } else { "$Arm.exe" }''')
child=child.replace("$child.Environment['NICONEON_AUTO_VIDEO_PATH'] = $clip","if ($Sample -ne 'unit') { throw 'Test executables only' }")
child=child.replace("'^(FAIL!|SKIP )'","'^(FAIL!|SKIP )'").replace("-notmatch '^PASS '","-notmatch '^(PASS |QINFO .* DRAW_JSON )'")
assert 'worker.exe' not in run.replace('draw-worker.exe','').replace('fault-worker.exe','')
assert run.count("'draw-gui.exe'")==2 and 'draw-worker.exe' in child
(base/'run.ps1').write_bytes(run.encode())
(base/'child.ps1').write_bytes(child.encode())
