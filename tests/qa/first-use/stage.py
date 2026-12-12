"""Apply only to scratch copies of the exact early-ink measured sources."""
import json
import sys
from hashlib import sha256
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = Path(sys.argv[1]).resolve()
assert not ROOT.is_relative_to(HERE.parents[2])
stage = ROOT/'worker'
src = stage/'src'
report = json.loads((ROOT/'early.json').read_bytes())
assert report['worker']['action'] == '9f6f9c1ed9a5341f9a945fe384eebc9656e4897e3bca6cdfecfdee4c73e36e20'
assert report['worker']['measured'] == 'f08fd4b719bcf7a2c110ea196c2558c599f311cd28a4708fed9d8e227e792186'


def template(name):
    return (HERE/name).read_text(encoding='utf8')


def digest(base):
    tree = sorted((f.relative_to(base).as_posix(), f) for f in base.rglob('*') if f.is_file())
    return sha256(b''.join(name.encode()+b'\0'+sha256(f.read_bytes()).digest() for name,f in tree)).hexdigest()


def sub(text, old, new, count=1):
    assert text.count(old) == count, (old,text.count(old))
    return text.replace(old,new)


def patch(f, *pairs):
    s = '#include "danmaku/UseClock.hpp"\n' + f.read_text(encoding='utf8')
    for pair in pairs:
        s = sub(s, *pair)
    f.write_bytes(s.encode())


assert digest(src) == report['worker']['measured']
(src/'danmaku/UseClock.hpp').write_bytes(template('UseClock.hpp').encode())
patch(src/'danmaku/DanmakuRasterWorker.cpp',
      ('QMutexLocker lock(&m_mutex);\n    Q_ASSERT(!m_busy',
       'InkUse::mark("submitLock"); QMutexLocker lock(&m_mutex); InkUse::mark("submitAcquired");\n    Q_ASSERT(!m_busy'),
      ('m_work.emplace(Work{generation, std::move(recipes), previewBytes});',
       'InkUse::mark("enqueue", int(recipes.size())); m_work.emplace(Work{generation, std::move(recipes), previewBytes});'),
      ('void DanmakuRasterWorker::run() {','''void DanmakuRasterWorker::run() {
    InkUse::lane = 2; InkUse::mark("threadBegin"); ++InkUse::runs;'''),
      ('work = std::move(*m_work);','InkUse::mark("dequeueLocked"); work = std::move(*m_work);'),
      ('Result result{work.generation, {}};', '''InkUse::key = 0;
        InkUse::mark("outsideLock", work.previewBytes > 0 ? 1 : 0, true);
        Result result{work.generation, {}};'''),
      ('for (auto &recipe : work.recipes) {','for (auto &recipe : work.recipes) { ++InkUse::key; InkUse::mark("recipe");'),
      ('if (preview) EarlyClock::sized.mark();','if (preview) EarlyClock::sized.mark(); InkUse::mark("sized");'),
      ('result.uploads.append(DanmakuTextSpriteCache::paint(recipe));',
       'InkUse::mark("paintBegin", -1, true); result.uploads.append(DanmakuTextSpriteCache::paint(recipe)); InkUse::mark("paintEnd", -1, true);'),
      ('bool postWake;\n        {\n            QMutexLocker lock(&m_mutex);',
       'bool postWake; InkUse::mark("publishLock");\n        {\n            QMutexLocker lock(&m_mutex); InkUse::mark("publishAcquired");'),
      ('m_resultAvailable.store(true, std::memory_order_release);','''InkUse::mark("releaseBefore", int(m_result->uploads.size()));
            m_resultAvailable.store(true, std::memory_order_release);
            InkUse::mark("releaseAfter");'''),
      ('if (postWake)\n            emit resultReady();','InkUse::mark("unlocked", int(postWake)); if (postWake) emit resultReady();'),
      ('auto result = std::exchange(m_result, std::nullopt);',
       'InkUse::mark("acquired"); auto result = std::exchange(m_result, std::nullopt);'))
patch(src/'danmaku/DanmakuTextSpriteCache.cpp',
      ('const int textWidth = QFontMetrics(font).horizontalAdvance(text);','''if (InkUse::lane == 1)
        ++InkUse::key;
    InkUse::mark("metricsBegin", -1, true);
    const QFontMetrics metrics(font);
    if (InkUse::lane == 2 && InkUse::probe.exchange(false))
        InkUse::entered.release();
    InkUse::mark("advanceBegin", -1, true);
    const int textWidth = metrics.horizontalAdvance(text);
    InkUse::mark("advanceEnd", -1, true);'''))
patch(src/'danmaku/DanmakuController.cpp',
      ('void DanmakuController::appendComments(const QVariantList &comments, qint64 playbackPositionMs) {','''void DanmakuController::appendComments(const QVariantList &comments, qint64 playbackPositionMs) {
    InkUse::observing = true;
    InkUse::admit = InkUse::mark("admit", int(comments.size()));
    InkUse::busy = m_previewBusy;
    InkUse::ready = int(m_previewImages.size());
    InkUse::published = m_rasterWorker.hasReadyResult();
    InkUse::mark("atAdmission", int(InkUse::published));'''),
      ('EarlyClock::request.mark();','InkUse::mark("previewRequest", int(recipes.size())); EarlyClock::request.mark();'),
      ('EarlyClock::actual.mark();','InkUse::mark("coldRequest"); EarlyClock::actual.mark();'),
      ('m_receiptConsumerId = consumerId;', 'InkUse::mark("receipt", int(m_pendingSpriteUploads.size())); m_receiptConsumerId = consumerId;'),
      ('EarlyClock::handoff.mark();', 'InkUse::mark("handoff"); EarlyClock::handoff.mark();',2),
      ('''    if (m_stoppingRaster || (!acknowledgeWake && !m_rasterWorker.hasReadyResult()))
        return false;''','''    if (m_stoppingRaster)
        return false;
    if (!acknowledgeWake) {
        if (InkUse::observing)
            InkUse::mark("pollBegin");
        const bool hasResult = m_rasterWorker.hasReadyResult();
        if (InkUse::observing)
            InkUse::mark("pollEnd", int(hasResult));
        if (!hasResult)
            return false;
    }'''),
      ('} else if (!uploadsLock.try_lock()) {','} else if (!uploadsLock.try_lock()) { InkUse::mark("tryFailed");'),
      ('std::unique_lock uploadsLock(m_pendingSpriteUploadsMutex, std::defer_lock);',
       'InkUse::mark("claimLock", int(acknowledgeWake)); std::unique_lock uploadsLock(m_pendingSpriteUploadsMutex, std::defer_lock);'),
      ('auto result = m_rasterWorker.takeResult(acknowledgeWake);','InkUse::mark("claimAttempt", int(acknowledgeWake)); auto result = m_rasterWorker.takeResult(acknowledgeWake);'),
      ('m_previewImages = std::move(result->uploads);','{ InkUse::mark("cached", int(result->uploads.size())); m_previewImages = std::move(result->uploads); }'))

patch(src/'danmaku/DanmakuRenderNodeItem.cpp',
      ('if (isVisible() && m_controller && m_controller->collectReadySpriteRaster())',
       'if (InkUse::observing) InkUse::mark("afterAnimating");\n            if (isVisible() && m_controller && m_controller->collectReadySpriteRaster())'))

# Attest the real controller clock separately. Zero means disarmed. No player,
# account, network or filesystem media access. The source is a memory fixture.
test = stage/'tests/e2e/rendernode_alignment_e2e.cpp'
s = test.read_text(encoding='utf8')
fixture = s[s.index('    const auto mixed =',s.index('void RenderNodeAlignmentE2E::desktopInk()')):s.index('    niconeon::FilterEngine filters;',s.index('void RenderNodeAlignmentE2E::desktopInk()'))]
patch(src/'app/CommentService.cpp',
      ('auto comments = generateSyntheticComments(id);',fixture+'            Result<CommentList> comments = input;'),
      ('PlaybackBatchResult result;\n        QString error;','InkUse::lane = 4; InkUse::mark("serviceTick", int(tick.positionMs)); PlaybackBatchResult result;\n        QString error;'))
patch(src/'app/ApplicationController.cpp',
      ('void ApplicationController::playbackTick() {','''void ApplicationController::playbackTick() {
    if (InkUse::nextTick) {
        const auto now = InkUse::nextTick;
        InkUse::mark("timerTick", now);
        InkUse::nextTick = now == 1050 ? 0 : now + 50;
        m_service.requestTick(now, false, false);
        ++m_sent;
        return;
    }'''),
      ('m_danmaku.appendComments(comments, batch.positionMs);',
       'm_danmaku.appendComments(comments, batch.positionMs); InkUse::appendEnd = InkUse::mark("appendEnd");'))
cmake = stage/'cmake/Tests.cmake'
cmake.write_bytes(sub(cmake.read_text(encoding='utf8'),'rendernode_alignment_e2e PRIVATE niconeon_render',
                      'rendernode_alignment_e2e PRIVATE niconeon_services niconeon_render').encode())

start = s.index('void RenderNodeAlignmentE2E::desktopInk_data()')
end = s.index('void RenderNodeAlignmentE2E::firstInk_data()', start)
a = s[start:end]
a = sub(a,'QTest::newRow("cold") << false;','''QTest::newRow("cold") << false;
    QTest::newRow("warmCold") << false;
    for (auto name : {"thread","ascii","other","warm","process","probe","service","expose"})
        QTest::newRow(name) << true;''')
a = a[:a.index('    const bool earlier')] + template('prepare.inc') + a[a.index('#ifdef INK_WORKER'):]
a = sub(a,'auto *result = DanmakuRenderNodeItem::updatePaintNode(node, data);','''InkUse::mark("syncBegin", completedSyncs.load() + 1);
            auto *result = DanmakuRenderNodeItem::updatePaintNode(node, data);
            InkUse::mark("syncEnd", completedSyncs.load() + 1);''')
a = sub(a,fixture,'')
a = sub(a,'    window.show();',fixture+'''    if (overlap) {
        // No extra sleep or warm-up barrier. Only use independently known,
        // filtered data before the real show/expose + blank-frame work.
        niconeon::CommentTimeline early("synthetic", input);
        niconeon::FilterEngine earlyFilters;
        niconeon::RuntimeProfileConfig earlyProfile;
        const niconeon::PlaybackTick earlyTick{950, false, false};
        const auto result = early.process({earlyTick}, earlyFilters, earlyProfile);
        QVERIFY(result && result->emitComments.isEmpty());
        const auto hints = early.previewFor(earlyTick, earlyFilters);
        QCOMPARE(hints.size(), 3);
        c.prepareUpcoming(hints);
    }
    InkUse::mark("show");
    window.show();''')
a = sub(a,'auto blank = sample();','InkUse::mark("exposed"); auto blank = sample(); InkUse::mark("blank");')
a = sub(a,'const auto origin = EarlyClock::ns();',template('controls.inc'))
a = sub(a,'    if (known) {','''    qint64 admit = 0, appendEnd = 0;
    bool busy = false, published = false;
    int ready = 0;
'''+template('service.inc')+'    if (known) {')
a = sub(a,'c.prepareUpcoming(initial);','InkUse::mark("offer950"); c.prepareUpcoming(initial);')
a = sub(a,'c.prepareUpcoming(hints);\n#endif','InkUse::mark("offer1000"); c.prepareUpcoming(hints);\n#endif')
a = a[:a.index('    QElapsedTimer timer;')] + '''    c.appendComments(batch, tick->lastPositionMs);
    appendEnd = InkUse::mark("appendEnd");
    admit = InkUse::admit;
    ready = InkUse::ready;
    busy = InkUse::busy;
    published = InkUse::published;
    }
    QVERIFY(admit > origin && appendEnd >= admit);
    const auto appendNs = appendEnd - admit;
''' + a[a.index('    int hits = 0;'):]
a = sub(a,'if (earlier)\n        c.prepareUpcoming({});','if (earlier && !serviceCase)\n        c.prepareUpcoming({});')
a = sub(a,'const auto cut = EarlyClock::ns();','const auto cut = InkUse::mark("grabBegin");')
a = sub(a,'const auto firstNs = timer.nsecsElapsed();','const auto firstNs = InkUse::mark("grabEnd") - admit; InkUse::observing = false;')
a = sub(a,'const auto settledNs = timer.nsecsElapsed();','const auto settledNs = InkUse::mark("stable") - admit;')
a = sub(a,'    using namespace EarlyClock;',template('emit.inc')+'    using namespace EarlyClock;')
test.write_bytes(('''#include "danmaku/UseClock.hpp"
#include "app/ApplicationController.hpp"
#include <QFontDatabase>
#include <QTemporaryDir>
#include <thread>
'''+s[:start]+a+s[end:]).encode())
manifest = dict(main=report['main'], parent='9d578073919e53822e3b154a504f7df3e4e22802',
                action=report['worker']['action'], prior=report['worker']['measured'],
                traced=digest(src),test=sha256(test.read_bytes()).hexdigest(),cmake=sha256(cmake.read_bytes()).hexdigest())
(ROOT/'use.json').write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf8')
print(manifest)
