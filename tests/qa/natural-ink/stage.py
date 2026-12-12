"""Build synthetic-only application trees outside this worktree, never edit the product."""
from pathlib import Path
from hashlib import sha256
import subprocess
import json
import sys

here = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
assert not root.is_relative_to(here.parents[2])
g1 = 'da103837349ce55979172bd1b0b1335f433a61f6'
report = json.loads((root/'early.json').read_text())
assert report['main'] == '03c080b5b08caac9446f4648b16967850efe7db4'


def digest(base):
    tree = sorted((f.relative_to(base).as_posix(), f) for f in base.rglob('*') if f.is_file())
    return sha256(b''.join(name.encode()+b'\0'+sha256(f.read_bytes()).digest() for name,f in tree)).hexdigest()


def get(name):
    return (here/name).read_text(encoding='utf8')


def old(name, checksum):
    data = subprocess.check_output(['git', 'show', g1+':tests/qa/g1-isolated/'+name])
    assert sha256(data).hexdigest() == checksum
    return data.decode()


def change(path, before, after):
    data = path.read_text(encoding='utf8')
    assert data.count(before)==1, (path,before)
    path.write_bytes(data.replace(before,after).encode())


isolation = old('stage.py','28af86b9d601d5052076ae4b9a74e4eedbfc1752c90f76b3c5df5a9b8453bb07')
guard = root/'guard'
guard.mkdir()
(guard/'g1.inc').write_bytes(get('Driver.inc').encode())
(guard/'isolate.py').write_bytes(('from pathlib import Path\nimport sys\nroot=Path(sys.argv[1])\n'+
                                  isolation[isolation.index('def edit'):]).encode())
out = dict(g1=g1,main=report['main'],action=report['worker']['action'])
for arm, expected in [('worker','f08fd4b719bcf7a2c110ea196c2558c599f311cd28a4708fed9d8e227e792186'),
                      ('gui','728ab1e4149a1adc1f8184a9cb67dfcdc592ae75a8a525e441ffe35becd1ba72')]:
    worker = arm=='worker'
    src = root/arm/'src'
    assert digest(src)==expected
    subprocess.run([sys.executable,'-B',str(guard/'isolate.py'),str(src.parent)],check=True)
    app = src/'app'
    dan = src/'danmaku'
    (src/'natural').mkdir()
    for f in ['Trace.hpp','Fixture.hpp']:
        (src/'natural'/f).write_bytes(get(f).encode())
    main = app/'main.cpp'
    gate = ('arm!="early" && arm!="confirmed"' if worker else 'arm!="gui"')
    change(main,'const bool smoke = qgetenv("NICONEON_G1_HOSTED") == "1";','''
    const QString arm=qEnvironmentVariable("NICONEON_ARM");
    auto scenario=qgetenv("NICONEON_CASE"), mode=qgetenv("NICONEON_SAMPLE");
    if (('''+gate+''') || (scenario!="fresh" && scenario!="late") ||
        (mode!="timing" && mode!="pixels")) return 70;
    Natural::confirmed=arm=="confirmed";
    Natural::late=scenario=="late";
    Natural::pixels=mode=="pixels";
    Natural::measuring.store(true);
    Natural::note("startup");
    '''+('qputenv("NICONEON_QA_PREVIEW","1"); qputenv("NICONEON_QA_RASTER","worker");' if worker else ''))
    change(main,'    niconeon::ApplicationController controller(','''    if (app.platformName()!="windows") return 71;
    const auto run=[&]() -> int {
    niconeon::ApplicationController controller(''')
    change(main,'    if (smoke)\n        qaSmoke(window, controller, clip);',
           '    Natural::drive(window, controller, clip);')
    change(main,'    return exitCode;', '''    return exitCode;
    };
    const int code=run();
    if (code) return code;
    return Natural::finish(arm,QDir(scratch).filePath("natural.json"));''')
    service = app/'CommentService.cpp'
    controller = app/'ApplicationController.cpp'
    motion = dan/'DanmakuController.cpp'
    cache = dan/'DanmakuTextSpriteCache.cpp'
    render = dan/'DanmakuRenderNodeItem.cpp'
    mpv = src/'playback/MpvItem.cpp'
    raster = dan/'DanmakuRasterWorker.cpp'
    for f in [service, controller, motion, cache, render, mpv]+([raster] if worker else []):
        f.write_bytes(b'#include "natural/Trace.hpp"\n'+f.read_bytes())
    change(app/'CommentService.hpp','void clearSession();','void clearSession();\n    void completeSyntheticFetch();')
    data=service.read_text(encoding='utf8')
    change(service,data[data.index('        if (syntheticCommentModeEnabled()'):data.index('    void tick(')],'''        if (!syntheticCommentModeEnabled() || id!="sm90001") qFatal("fixture mismatch");
        held=true;
        Natural::note("fetch");
        if (!Natural::late) releaseQa();
    }
    bool held=false;
    void releaseQa() {
        if (!held || !current(m_generation)) { Natural::invalid.store(true); return; }
        held=false;
        auto list=Natural::fixture();
        Natural::note("available",int(list.size()),Natural::media.load());
        commit(std::move(list),CommentSource::Network,m_generation);
    }
''')
    service.write_bytes(b'#include "natural/Fixture.hpp"\n'+service.read_bytes())
    change(service,'void CommentService::clearSession() {','''void CommentService::completeSyntheticFetch() {
    if (!post([](CommentWorker &w){ w.releaseQa(); })) Natural::invalid.store(true);
}
void CommentService::clearSession() {''')
    change(controller,'m_totalComments = count;', 'm_totalComments = count; Natural::note("opened",int(count),Natural::media.load());')
    change(controller,'m_dropped += result.droppedComments;', '''m_dropped += result.droppedComments;
        Natural::note("batch",int(result.droppedComments),int(result.coalescedComments),
                       result.lastPositionMs,result.replacesOverlay,result.emitComments.size());
        for (const auto &ev : result.emitComments)
            Natural::note("emit",ev.commentId.toInt(),int(result.lastPositionMs),ev.atMs,result.replacesOverlay);''')
    call='m_danmaku.appendComments(comments, batch.positionMs);'
    change(controller,call,'''const auto start=Natural::now();
    int id=comments.front().toMap().value("comment_id").toString().toInt();
    for (const auto &ev : comments)
        Natural::note("admit",ev.toMap().value("comment_id").toString().toInt(),int(batch.positionMs),
                      Natural::media.load(),comments.size(),0,0,start);
    '''+('''if (Natural::confirmed) Natural::note("proposal",id,m_danmaku.prepareConfirmed(comments));''' if worker else '')+'''
    m_danmaku.appendComments(comments, batch.positionMs);
    Natural::note("appendEnd",id,int(comments.size()),Natural::now()-start);''')
    call='mpv_render_context_render(m_state->renderContext, parameters)'
    change(mpv,call+';', 'if ('+call+' < 0) Natural::invalid.store(true);\n        Natural::note("video",Natural::media.load());')
    change(motion,'m_renderSnapshot = newSnapshot;', 'm_renderSnapshot = newSnapshot; Natural::snapshot("snapshot",newSnapshot,++Natural::snapshots);')
    if worker:
        change(dan/'DanmakuController.hpp','void prepareUpcoming(const QStringList &texts);',
               'void prepareUpcoming(const QStringList &texts);\n    int prepareConfirmed(const QVariantList &);')
        point='void DanmakuController::prepareUpcoming(const QStringList &texts) {'
        change(motion,point,get('Confirmed.inc')+'\n'+point)
        for tok,msg in [('EarlyClock::request.mark();','"preview",int(recipes.size())'),
                        ('EarlyClock::actual.mark();','"dispatch"'), ('++EarlyClock::preempt;', '"preempt"'),
                        ('m_previewHits += hits;', '"hits",int(hits)'),
                        ('m_previewHits += ordered.size();','"hits",int(ordered.size())')]:
            change(motion,tok,tok+' Natural::note('+msg+');')
        change(raster,'void DanmakuRasterWorker::run() {','void DanmakuRasterWorker::run() { Natural::painting=1;')
        change(raster,'const bool preview = work.previewBytes > 0;',
               'const bool preview = work.previewBytes > 0; Natural::note("work",int(work.recipes.size()),preview);')
        change(raster,'m_resultAvailable.store(true, std::memory_order_release);',
               'Natural::note("publish",int(m_result->uploads.size()),preview); m_resultAvailable.store(true, std::memory_order_release);')
    width='const int textWidth = '+('QFontMetrics(font)' if worker else 'metrics')+'.horizontalAdvance(text);'
    change(cache,width,'const auto start=Natural::now(); '+width+' Natural::note("width",Natural::painting,text.size(),Natural::now()-start);')
    change(render,'m_frameSnapshot = frame;', '''m_frameSnapshot = frame;
        ++Natural::syncs;
        Natural::note("view",Natural::syncs,Natural::media.load(),m_itemSize.width(),m_itemSize.height(),m_devicePixelRatio);
        Natural::snapshot("sync",frame,Natural::syncs);''')
    tok='SpriteRecord &record = m_sprites[upload.spriteId];'
    change(render,tok,'Natural::received(upload); '+tok)
    tok='    void buildAtlasInstances() {'
    change(render,tok,get('Pixels.inc')+'\n'+tok+'\n        for (auto &ids : qaIds) ids.clear();')
    change(render,'instances.push_back(InstanceData{','qaIds[record.pageIndex].append(instance.commentId.toInt());\n            instances.push_back(InstanceData{')
    change(render,'int drawCallsThisFrame = 0;', '''int drawCallsThisFrame = 0;
        if (Natural::renderer.isEmpty()) {
            Natural::vendor=reinterpret_cast<const char *>(glGetString(GL_VENDOR));
            Natural::renderer=reinterpret_cast<const char *>(glGetString(GL_RENDERER));
            Natural::version=reinterpret_cast<const char *>(glGetString(GL_VERSION));
        }
        ++Natural::draws;
        Natural::note("draw",Natural::draws,Natural::syncs,Natural::media.load());
        Natural::snapshot("pose",m_frameSnapshot,Natural::draws);''')
    call='glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());'
    change(render,call,'''const auto samples=Natural::pixels ? probes(pageIndex,mvp,targetSize) : QVector<Sample>();
                        '''+call+'''
                        submitted(pageIndex,int(instances.size()),samples);
                        if (glGetError()!=GL_NO_ERROR) Natural::invalid.store(true);''')
    out[arm]={'before':expected,'after':digest(src)}
(root/'natural.json').write_text(json.dumps(out,indent=2)+'\n',encoding='utf8')
