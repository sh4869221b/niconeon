"""Install diagnostic hooks in a disposable, exact source tree."""
from pathlib import Path
import shutil
import sys


def substitute(text, anchor, replacement):
    if text.count(anchor) != 1:
        raise ValueError(f"expected a unique anchor: {anchor!r}")
    return text.replace(anchor, replacement, 1)


def change(root, file, pairs, include=True):
    path = root / file
    text = path.read_text(encoding="utf-8")
    if include:
        text = '#include "app/MotionPlaybackQa.hpp"\n' + text
    for anchor, replacement in pairs:
        text = substitute(text, anchor, replacement)
    path.write_text(text, encoding="utf-8")


def main():
    root = Path(sys.argv[1])
    candidate = sys.argv[2] == "candidate"
    for name in ("MotionPlaybackQa.hpp", "MotionPlaybackQa.cpp"):
        shutil.copyfile(Path(__file__).parent / name, root / "src/app" / name)
    cmake = root / "CMakeLists.txt"
    suffix = "\ntarget_sources(niconeon PRIVATE src/app/MotionPlaybackQa.cpp)\n"
    if candidate:
        suffix += "target_compile_definitions(niconeon PRIVATE NICONEON_MOTION_AB_CANDIDATE)\n"
    with cmake.open("a", encoding="utf-8") as stream:
        stream.write(suffix)
    change(root, "src/app/main.cpp", [
        ('#include <QQuickWindow>', '#include <QQuickWindow>\n#include <QScopeGuard>'),
        ('    niconeon::ServiceOptions options;', '''    if (!motionqa::configure())
        return 64;
    int exitStatus = 1;
    {
    niconeon::ServiceOptions options;
    options.memoryStore = true;'''),
        ('    options.fetch.cookie = qgetenv("NICONICO_COOKIE");\n    if (options.fetch.cookie.isEmpty())\n'
         '        options.fetch.cookie = qgetenv("NICONEON_NICONICO_COOKIE");\n', ''),
        ('    niconeon::ApplicationController controller(options);\n    QQmlApplicationEngine engine;',
         '''    const auto qaController = qScopeGuard([] { motionqa::stage("controller-destroyed"); });
    niconeon::ApplicationController controller(options);
    const auto qaEngine = qScopeGuard([] { motionqa::stage("qml-engine-destroyed"); });
    QQmlApplicationEngine engine;'''),
        ('    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/Niconeon/Main.qml")));',
         '''    motionqa::stage("qml-load-started");
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/Niconeon/Main.qml")));
    motionqa::stage("qml-load-returned");'''),
        ('    const int exitCode = app.exec();\n    return loadFailed ? 1 : exitCode;', '''
    if (!loadFailed) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (!window)
            return 65;
        motionqa::attach(window);
    }
    motionqa::stage("event-loop-entered");
    exitStatus = loadFailed ? 1 : app.exec();
    motionqa::beforeTeardown();
    }
    return motionqa::writeReport(exitStatus);'''),
    ])
    change(root, "src/ui/qml/Main.qml", [
        ('    width: 1280\n    height: 800', '''    flags: Qt.Window | Qt.FramelessWindowHint
    width: motionQaHosted ? 640 : 1280
    height: motionQaHosted ? 480 : 800'''),
    ], include=False)
    change(root, "src/app/main.cpp", [
        ('    engine.rootContext()->setContextProperty(QStringLiteral("application"), &controller);',
         '''    engine.rootContext()->setContextProperty(QStringLiteral("application"), &controller);
    engine.rootContext()->setContextProperty(QStringLiteral("motionQaHosted"),
                                              qEnvironmentVariable("NICONEON_MOTION_AB_MODE").endsWith("hosted"));'''),
    ], include=False)
    change(root, "src/app/ApplicationController.cpp", [
        ('    m_profile = makeRuntimeProfile(m_selectedProfile, overrides);',
         '    m_profile = makeRuntimeProfile(m_selectedProfile, overrides);\n'
         '    motionqa::profile(m_profile.targetFps, m_profile.maxEmitPerTick, m_profile.coalesceSameContent);'),
        ('        m_totalComments = count;', '        motionqa::offered(count);\n        m_totalComments = count;'),
        ('        m_results += static_cast<int>(result.processedTicks);',
         '        motionqa::source(result.droppedComments, result.coalescedComments, result.emitComments.size());\n'
         '        m_results += static_cast<int>(result.processedTicks);'),
        ('        if (m_renderQueue.size() >= 2) {',
         '        if (m_renderQueue.size() >= 2) {\n            motionqa::guiDrop(result.emitComments.size());'),
        ('    connect(player, &MpvItem::errorOccurred, this, [this](const QString &message) { toast(message); });',
         '''    connect(player, &MpvItem::errorOccurred, this, [this](const QString &message) {
        motionqa::playerError();
        toast(message);
    });
    connect(player, &MpvItem::positionMsChanged, this, [this, player] {
        const auto pos = player->positionMs();
        motionqa::media(pos);
        if (!m_closing && motionqa::injectCap(pos)) {
            QVariantList stimulus;
            stimulus.reserve(motionqa::capReplayIds);
            for (int i = 0; i < motionqa::capReplayIds; ++i) {
                const auto id = QString::number(i);
                motionqa::appendAttempt(id);
                stimulus.append(QVariantMap{{"comment_id", id},
                                            {"user_id", i == motionqa::capReplayIds - 1 ? "motion-cap-witness" : "motion-cap"},
                                            {"at_ms", motionqa::feedStartMs}, {"text", QStringLiteral("Motion QA %1").arg(i % 16)}});
            }
            m_danmaku.appendComments(stimulus, motionqa::feedStartMs);
        }
        if (!m_closing && motionqa::fadeCapWitness(pos))
            m_danmaku.applyNgUserFade(QStringLiteral("motion-cap-witness"));
        if (!m_closing && motionqa::finishedMedia(pos, m_danmaku.renderSnapshot()->instances.size()))
            shutdown();
    });'''),
        ('        comments.push_back(QVariantMap{{"comment_id", comment.commentId},',
         '        motionqa::appendAttempt(comment.commentId);\n'
         '        comments.push_back(QVariantMap{{"comment_id", comment.commentId},'),
        ('    m_perfTimer.start();', '    // Keep the same high profile for both diagnostic schedules.'),
        ('    m_closing = true;', '    motionqa::shutdownStarted();\n    m_closing = true;'),
    ])
    # Deterministic identity and style, with actual timeline playback and no network.
    change(root, "src/comments/SyntheticComments.cpp", [
        ('    return qEnvironmentVariable("NICONEON_SYNTHETIC_COMMENTS").compare(QStringLiteral("ramp"), Qt::CaseInsensitive) ==\n'
         '           0;', '    return true;'),
        ('Result<CommentList> generateSyntheticComments(const QString &videoId) {',
         'Result<CommentList> generateSyntheticComments(const QString &) {'),
    ])
    path = root / "src/comments/SyntheticComments.cpp"
    source = path.read_text(encoding="utf-8")
    start = source.index("namespace {")
    end = source.index("bool syntheticCommentModeEnabled", start)
    source = source[:start] + source[end:]
    start = source.index("    const auto duration")
    end = source.index("    if (auto valid", start)
    source = source[:start] + '''    const auto perSecond = motionqa::rate();
    CommentList comments;
    comments.reserve(motionqa::seconds() * perSecond);
    for (int second = 0; second < motionqa::seconds(); ++second) {
        for (int i = 0; i < perSecond; ++i) {
            const auto id = second * perSecond + i;
            comments.append({QString::number(id), motionqa::feedStartMs + second * 1000 + i * 1000 / perSecond,
                             QStringLiteral("synthetic-user-%1").arg(id % 200),
                             QStringLiteral("Motion QA %1 共同描画").arg(id % 16)});
        }
    }
''' + source[end:]
    path.write_text(source, encoding="utf-8")

    additions = [
        ('void DanmakuController::onFrame() {', '''void DanmakuController::onFrame() {
    const auto qaStart = motionqa::now();
    const auto qaTiming = qScopeGuard([qaStart] { motionqa::guiFrame(qaStart); });'''),
        ('        m_items[row] = item;', '        m_items[row] = item;\n        motionqa::activated(item.commentId);'),
    ]
    if candidate:
        additions += [
            ('    const int active = activeItemCount();\n    if (m_updateWorker) {',
             '    const int active = activeItemCount();\n    motionqa::motionTick(active);\n    if (m_updateWorker) {'),
            ('            if (active)\n                runFrameSingleThread(elapsedMs, now);',
             '            motionqa::guiFallback();\n            if (active)\n                runFrameSingleThread(elapsedMs, now);'),
            ('    m_updateWorker->setGeneration(++m_workerGeneration);',
             '    motionqa::edit(0, 0, true);\n    m_updateWorker->setGeneration(++m_workerGeneration);'),
            ('        m_items[row].motionEditedAt = m_workerSeq;\n        if (m_workerFullReset)\n            continue;',
             '''        m_items[row].motionEditedAt = m_workerSeq;
        if (m_workerFullReset) {
            motionqa::coalescedEdit(true);
            continue;
        }'''),
            ('        if (pending != m_workerEdits.end()) {\n            pending.value() |= removed;',
             '''        if (pending != m_workerEdits.end()) {
            motionqa::coalescedEdit(false);
            pending.value() |= removed;'''),
            ('    for (const int row : rows) {\n        if (row < 0 || row >= m_items.size())\n            continue;\n'
             '        m_items[row].motionEditedAt',
             '    motionqa::edit(removed ? 0 : rows.size(), removed ? rows.size() : 0, false);\n'
             '    for (const int row : rows) {\n        if (row < 0 || row >= m_items.size())\n            continue;\n'
             '        m_items[row].motionEditedAt'),
            ('    auto *worker = m_updateWorker;\n    if (!QMetaObject::invokeMethod(',
             '''    const auto qaUpserts = batch.upsertRows.size();
    const auto qaRemoves = batch.removeRows.size();
    const auto qaReset = batch.fullReset;
    auto *worker = m_updateWorker;
    if (!QMetaObject::invokeMethod('''),
            ('    m_workerFlightSeq = frame->seq;',
             '    motionqa::request(qaUpserts, qaRemoves, qaReset, true);\n    m_workerFlightSeq = frame->seq;'),
            ('void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {',
             '''void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {
    motionqa::acknowledgement(frame && !m_motionStopping && frame->seq == m_workerFlightSeq &&
                              frame->generation == m_workerGeneration);'''),
        ]
    else:
        additions += [
            ('    if (activeItemCount() == 0) {\n        maybeWritePerfLog(now);',
             '    motionqa::motionTick(activeItemCount());\n    if (activeItemCount() == 0) {\n        maybeWritePerfLog(now);'),
            ('    batch->upsertRows = workerRows;', '''    batch->upsertRows = workerRows;
    motionqa::edit(workerRows.size(), 0, false);
    motionqa::request(workerRows.size(), 0, false, false);'''),
            ('    batch->removeRows = uniqueRows;', '''    batch->removeRows = uniqueRows;
    motionqa::edit(0, uniqueRows.size(), false);
    motionqa::request(0, uniqueRows.size(), false, false);'''),
            ('    batch->upsertRows = buildAllWorkerRowStates();', '''    batch->upsertRows = buildAllWorkerRowStates();
    motionqa::edit(0, 0, true);
    motionqa::request(batch->upsertRows.size(), 0, true, false);'''),
            ('    const bool enqueued = QMetaObject::invokeMethod(m_updateWorker, "processFrame", Qt::QueuedConnection,',
             '    motionqa::request(0, 0, false, true);\n'
             '    const bool enqueued = QMetaObject::invokeMethod(m_updateWorker, "processFrame", Qt::QueuedConnection,'),
            ('void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {',
             '''void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {
    motionqa::acknowledgement(frame && frame->seq == m_workerSeq);'''),
        ]
    change(root, "src/danmaku/DanmakuController.cpp", additions)
    change(root, "src/danmaku/DanmakuController.cpp", [
        ('#include <QDateTime>', '#include <QDateTime>\n#include <QScopeGuard>'),
        ('    m_renderSnapshot = newSnapshot;', '''    motionqa::stampSnapshot(newSnapshot->qaSequence, newSnapshot->qaPublishedUs);
    m_renderSnapshot = newSnapshot;'''),
    ], include=False)
    change(root, "src/danmaku/DanmakuRenderFrame.hpp", [
        ('struct DanmakuRenderFrame {', '''struct DanmakuRenderFrame {
    quint64 qaSequence = 0;
    qint64 qaPublishedUs = 0;'''),
    ], include=False)
    change(root, "src/playback/MpvItem.cpp", [
        ('    connect(m_state->notifier.get(), &MpvNotifier::updateRequested, this, &MpvItem::update, Qt::QueuedConnection);',
         '''    connect(m_state->notifier.get(), &MpvNotifier::updateRequested, this, [this] {
        motionqa::videoUpdate();
        update();
    }, Qt::QueuedConnection);'''),
        ('    mpv_set_option_string(m_mpv, "vo", "libmpv");', '''
    for (const auto *name : {"config", "load-scripts", "save-position-on-quit", "gpu-shader-cache", "icc-cache"}) {
        if (mpv_set_option_string(m_mpv, name, "no") < 0) {
            motionqa::playerError();
            mpv_terminate_destroy(m_mpv);
            m_mpv = nullptr;
            m_state->handle = nullptr;
            return;
        }
    }
    mpv_set_option_string(m_mpv, "vo", "libmpv");'''),
        ('        mpv_render_context_render(m_state->renderContext, parameters);', '''
        mpv_render_frame_info info{};
        const int infoResult = mpv_render_context_get_info(m_state->renderContext,
                                                          {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});
        const int status = mpv_render_context_render(m_state->renderContext, parameters);
        motionqa::video(infoResult >= 0 ? info.flags : 0, status, QOpenGLContext::currentContext());'''),
    ])
    overlay = [
        ('#include "danmaku/DanmakuRenderNodeItem.hpp"',
         '#include "danmaku/DanmakuRenderNodeItem.hpp"\n#include <QTimer>'),
        ('        snapshot = m_controller->renderSnapshot();',
         '''        snapshot = m_controller->renderSnapshot();
        motionqa::synchronizedSnapshot(snapshot ? snapshot->qaSequence : 0, snapshot ? snapshot->qaPublishedUs : 0);'''),
        ('void DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged() {\n    update();\n}',
         '''void DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged() {
    const int delayMs = motionqa::overlayDelayMs();
    if (delayMs < 0) {
        motionqa::overlayUpdate();
        update();
        return;
    }
    motionqa::overlayReceived();
    const auto receivedAtUs = motionqa::now();
    m_qaOverlayLatestReceivedAtUs = receivedAtUs;
    if (m_qaOverlayUpdatePending) {
        motionqa::overlayCoalesced();
        return;
    }
    const auto dispatch = [this, receivedAtUs] {
        m_qaOverlayUpdatePending = false;
        motionqa::overlayDispatched(receivedAtUs, m_qaOverlayLatestReceivedAtUs);
        motionqa::overlayUpdate();
        update();
    };
    if (motionqa::overlayNextEvent()) {
        m_qaOverlayUpdatePending = true;
        if (!QMetaObject::invokeMethod(this, dispatch, Qt::QueuedConnection))
            dispatch();
        return;
    }
    if (!delayMs) {
        dispatch();
        return;
    }
    m_qaOverlayUpdatePending = true;
    QTimer::singleShot(delayMs, Qt::PreciseTimer, this, dispatch);
}'''),
        ('        const QVector<DanmakuRenderInstance> &instances = currentInstances();\n        ++m_frameSequence;',
         '        const QVector<DanmakuRenderInstance> &instances = currentInstances();\n'
         '        motionqa::geometry(instances, itemSize.width(), itemSize.height(), m_devicePixelRatio);\n'
         '        ++m_frameSequence;'),
        ('        m_perfDrawCalls += drawCallsThisFrame;', '''        if (drawCallsThisFrame > 0 && backendForRender == DanmakuRendererBackend::FrameImage)
            motionqa::drawFallback();
        m_perfDrawCalls += drawCallsThisFrame;'''),
    ]
    for buffer, entry, ids in (("Instance", "InstanceData", "instances"), ("Vertex", "Vertex", "vertices")):
        plural = {"Instance": "Instances", "Vertex": "Vertices"}[buffer]
        qa = f"m_qa{buffer}Ids"
        draw = ("glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());" if buffer == "Instance"
                else "glDrawArrays(GL_TRIANGLES, 0, vertices.size());")
        divisor = "" if buffer == "Instance" else " / 6"
        overlay.extend([
            (f"        clearPage{buffer}Buffers();\n\n        for (const DanmakuRenderInstance",
             f"        clearPage{buffer}Buffers();\n        {qa}.resize(m_atlasPages.size());\n"
             f"        for (auto &pageIds : {qa})\n            pageIds.clear();"
             "\n\n        for (const DanmakuRenderInstance"),
            (f"            QVector<{entry}> &{ids} = m_page{plural}[record.pageIndex];", f"""
            const bool intersects = instance.alpha > 0 && instance.x < m_itemSize.width() &&
                instance.x + record.logicalSize.width() > 0 && instance.y < m_itemSize.height() &&
                instance.y + record.logicalSize.height() > 0;
            {qa}[record.pageIndex].append(intersects ? instance.commentId : QString{{}});
            QVector<{entry}> &{ids} = m_page{plural}[record.pageIndex];"""),
            (draw, draw + f"\n                        motionqa::draw({qa}[pageIndex], {ids}.size(){divisor});"),
            (f"    QVector<QVector<{entry}>> m_page{plural};",
             f"    QVector<QVector<{entry}>> m_page{plural};\n    QVector<QStringList> {qa};"),
        ])
    change(root, "src/danmaku/DanmakuRenderNodeItem.cpp", overlay)
    change(root, "src/danmaku/DanmakuRenderNodeItem.hpp", [
        ("    QPointer<DanmakuController> m_controller;",
         "    bool m_qaOverlayUpdatePending = false;\n    qint64 m_qaOverlayLatestReceivedAtUs = 0;\n    QPointer<DanmakuController> m_controller;"),
    ], include=False)


if __name__ == "__main__":
    main()
