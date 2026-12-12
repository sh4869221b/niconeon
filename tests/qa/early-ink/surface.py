"""Same input, IDs, viewport, pose and first forced sync as the original desktopInk oracle."""


def adapt(text):
    def change(before, after):
        nonlocal text
        assert text.count(before)==1, before
        text=text.replace(before, after)
    change('void RenderNodeAlignmentE2E::desktopInk_data() {','''#include "danmaku/timing.hpp"

void RenderNodeAlignmentE2E::desktopInk_data() {''')
    change('    QTest::newRow("known") << true;', '''    QTest::newRow("lead") << true;
    QTest::newRow("landed") << true;
    QTest::newRow("known") << true;''')
    change('    QFETCH(bool, known);','''    QFETCH(bool, known);
    const QByteArray mode = QTest::currentDataTag();
    const bool landed = mode == "landed";
    const bool earlier = landed || mode == "lead";''')
    change('    if (known) {\n        timeline.emplace("synthetic", input);','''    const auto origin = EarlyClock::ns();
    const auto relative = [=](qint64 n) -> qint64 { return n ? n - origin : -1; };
    int firstOffer = 0;
    int firstState = 0;
    if (known) {
        timeline.emplace("synthetic", input);
        if (earlier) {
            // Relative to an already known dataset: two existing tick opportunities.
            // GUI and worker receive identical comments only on the third response.
            const niconeon::PlaybackTick anchor{950, false, landed};
            const auto restore = timeline->process({anchor}, filters, profile);
            QVERIFY(restore && restore->emitComments.isEmpty() && restore->replacesOverlay == landed);
            if (landed)
                c.resetForSeek();
#ifdef EARLY_CANDIDATE
            const auto initial = timeline->previewFor(anchor, filters);
            QCOMPARE(initial.size(), 3);
#else
            const auto initial = landed ? QStringList{} : timeline->upcoming(filters);
            QVERIFY(initial.isEmpty());
#endif
            firstOffer = int(initial.size());
            c.prepareUpcoming(initial);
            QTest::qWait(50);
            QCOMPARE(c.activeItemCount(), 0);
            QVERIFY(c.m_pendingSpriteUploads.isEmpty());
            firstState = int(c.m_previewImages.size());
        }''')
    change('        const auto hints = timeline->upcoming(filters);','''#ifdef EARLY_CANDIDATE
        const auto hints = timeline->previewFor({1000, false, false}, filters);
#else
        const auto hints = timeline->upcoming(filters);
#endif''')
    change('    timer.start();\n    c.appendComments(batch, tick->lastPositionMs);','''    const auto admit = EarlyClock::ns();
    const auto busy = c.m_previewBusy;
    const int ready = int(c.m_previewImages.size());
    const bool published = c.m_rasterWorker.hasReadyResult();
    timer.start();
    c.appendComments(batch, tick->lastPositionMs);''')
    change('    // Freeze a fully entered pose','''    if (earlier)
        c.prepareUpcoming({}); // Same post-append call as the real service.
    // Freeze a fully entered pose''')
    change('    const auto first = sample();','''    const auto cut = EarlyClock::ns();
    const auto first = sample();
    const int grabHits = int(c.m_previewHits);''')
    change('    const QJsonObject result{{"known", known},','''    using namespace EarlyClock;
    QJsonObject events;
    auto record = [&](const char *key, Once &point) {
        events.insert(QString::fromLatin1(key), QJsonArray{relative(point.first.load()),point.count.load()});
    };
    record("request", EarlyClock::request);
    record("start", EarlyClock::start);
    record("sized", EarlyClock::sized);
    record("paint", EarlyClock::paint);
    record("publish", EarlyClock::publish);
    record("claim", EarlyClock::claim);
    record("handoff", EarlyClock::handoff);
    record("cancelled", EarlyClock::cancelled);
    record("actual", EarlyClock::actual);
    const QJsonObject result{{"known", known},
                             {"scenario", QString::fromLatin1(mode)},
                             {"initialOffer",firstOffer}, {"readyAtRefresh",firstState},
                             {"previewBusy",busy}, {"readyAtAdmission",ready}, {"publishedAtAdmission",published},
                             {"admissionNs",relative(admit)}, {"beforeGrabNs",relative(cut)},
                             {"events",events}, {"mismatch",EarlyClock::mismatch.load()},
                             {"previewCount",EarlyClock::produced.load()}, {"preempt",EarlyClock::preempt.load()},
                             {"grabHits",grabHits}, {"finalHits",int(c.m_previewHits)},''')
    return text
