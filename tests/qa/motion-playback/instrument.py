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
    fixture = sys.argv[3]
    if len(fixture) != 64 or any(c not in "0123456789abcdef" for c in fixture):
        raise ValueError("invalid fixture SHA-256")
    revision = sys.argv[4]
    if len(revision) != 40 or any(c not in "0123456789abcdef" for c in revision):
        raise ValueError("invalid product commit")
    candidate = sys.argv[2] in ("previous", "candidate")
    for name in ("MotionPlaybackQa.hpp", "MotionPlaybackQa.cpp"):
        shutil.copyfile(Path(__file__).parent / name, root / "src/app" / name)
    diag = root / "src/app/MotionPlaybackQa.cpp"
    diag.write_text(diag.read_text(encoding="utf-8").replace("@FIXTURE_SHA@", fixture).replace("@PRODUCT_SHA@", revision), encoding="utf-8")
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
            stimulus.reserve(motionqa::capRows());
            for (int i = 0; i < motionqa::capRows(); ++i) {
                const auto id = QString::number(i);
                motionqa::appendAttempt(id);
                stimulus.append(QVariantMap{{"comment_id", id},
                                            {"user_id", i == motionqa::capRows() - 1 ? "motion-cap-witness" : "motion-cap"},
                                            {"at_ms", motionqa::feedStartMs}, {"text", QStringLiteral("Motion QA %1").arg(i % 16)}});
            }
            motionqa::event("append_begin", stimulus.size());
            m_danmaku.appendComments(stimulus, motionqa::feedStartMs);
            motionqa::event("append_end", stimulus.size());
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
        ('    item.active = false;', '    motionqa::retired(item.commentId);\n    item.active = false;'),
    ]
    if candidate:
        additions += [
            ('    const int active = activeItemCount();\n    if (m_workerEnabled && m_updateWorker) {',
             '    const int active = activeItemCount();\n    motionqa::motionTick(active);\n    if (m_workerEnabled && m_updateWorker) {'),
            ('        ++m_motion.fallbackFrames;', '        motionqa::guiFallback();\n        ++m_motion.fallbackFrames;'),
            ('    if (m_workerBusy)\n        m_motion.submitted(bytes);',
             '    if (m_workerBusy) {\n        motionqa::request(qaUpserts, qaRemoves, qaReset, true);\n'
             '        m_motion.submitted(bytes);\n    }'),
            ('    m_workerBusy = QMetaObject::invokeMethod(',
             '    const auto qaUpserts = batch.upsertRows.size();\n    const auto qaRemoves = batch.removeRows.size();\n'
             '    const auto qaReset = batch.fullReset;\n    m_workerBusy = QMetaObject::invokeMethod('),
            ('void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {',
             'void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {\n'
             '    motionqa::acknowledgement(m_workerBusy && frame && frame->seq == m_workerSeq &&\n'
             '                              frame->generation == m_motion.epoch->load());'),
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
    send = ("    m_workerBusy = QMetaObject::invokeMethod(" if candidate else
            '    const bool enqueued = QMetaObject::invokeMethod(m_updateWorker, "processFrame", Qt::QueuedConnection,')
    payload = "frame" if candidate else "frameInput"
    change(root, "src/danmaku/DanmakuController.cpp", [
        ('    m_lastTickMs = now;', '''    motionqa::event(m_workerBusy ? "busy_tick" : "tick", elapsedMs, m_workerSeq);
    m_lastTickMs = now;'''),
        (send, f'    motionqa::event("send", {payload}->elapsedMs, {payload}->seq);\n' + send),
        ('void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {',
         '''void DanmakuController::handleWorkerFrame(DanmakuWorkerFramePtr frame) {
    const auto qaReply = motionqa::now();
    motionqa::event("receipt", frame ? frame->elapsedMs : -1, frame ? frame->seq : 0);
    const auto qaTimedReply = qScopeGuard([qaReply] { motionqa::guiReply(qaReply); });'''),
        ('    newSnapshot->instances = m_renderCache;',
         '''    newSnapshot->instances = m_renderCache;
    motionqa::published(m_renderCache, m_viewportWidth);'''),
    ], include=False)
    worker = root / "src/danmaku/DanmakuUpdateWorker.cpp"
    text = worker.read_text(encoding="utf-8")
    start = text.index("{", text.index("void DanmakuUpdateWorker::processFrame(")) + 1
    text = text[:start] + '''
    if (frame)
        motionqa::workerEvent("worker", frame->elapsedMs, frame->seq);
''' + text[start:]
    assert text.count("emit frameProcessed(frame);") == (3 if candidate else 2)
    text = text.replace("emit frameProcessed(frame);",
                        '{ motionqa::workerEvent("reply", frame->elapsedMs, frame->seq); emit frameProcessed(frame); }')
    worker.write_text('#include "app/MotionPlaybackQa.hpp"\n' + text, encoding="utf-8")
    change(root, "src/danmaku/DanmakuController.cpp", [
        ('#include <QDateTime>', '#include <QDateTime>\n#include <QScopeGuard>'),
    ], include=False)
    change(root, "src/playback/MpvItem.cpp", [
        ('    double posSec = 0.0;', '''    auto *output = mpv_get_property_string(m_mpv, "current-ao");
    double avsync = 0.0;
    const bool validAudio = mpv_get_property(m_mpv, "avsync", MPV_FORMAT_DOUBLE, &avsync) >= 0;
    motionqa::audio(QString::fromUtf8(output), validAudio, avsync);
    mpv_free(output);
    double posSec = 0.0;'''),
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


if __name__ == "__main__":
    main()
