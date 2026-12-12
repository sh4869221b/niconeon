"""Build the QA app from a clean, disposable copy of the exact main tree."""
from pathlib import Path
import subprocess
import sys

root = Path(sys.argv[1])
git = ["git", "-C", str(root)]
if (
    subprocess.check_output(git + ["rev-parse", "HEAD"], text=True).strip()
    != "03c080b5b08caac9446f4648b16967850efe7db4"
    or subprocess.check_output(git + ["branch", "--show-current"], text=True).strip()
    or subprocess.check_output(git + ["status", "--porcelain"])
):
    sys.exit("Expected a clean detached 03c080b5 worktree")


def edit(name, replacements):
    path = root / name
    source = path.read_text(encoding="utf8")
    for old, new in replacements:
        if source.count(old) != 1:
            raise ValueError("Unexpected source anchor in " + name)
        source = source.replace(old, new)
    path.write_bytes(source.encode("utf8"))


edit("src/app/ApplicationController.hpp", [
    ("ServiceOptions options = {}, QObject *parent = nullptr);", "ServiceOptions options, QObject *parent, const QString &settingsFile);"),
])
edit("src/app/ApplicationController.cpp", [
    ("ServiceOptions options, QObject *parent)", "ServiceOptions options, QObject *parent, const QString &settingsFile)"),
    (": QObject(parent), m_service", ": QObject(parent), m_settings(settingsFile, QSettings::IniFormat), m_service"),
    ("m_danmaku(this) {", "m_danmaku(this) {\n"
     "    m_settings.setFallbacksEnabled(false);"),
])
edit("src/playback/MpvItem.cpp", [
    ('    mpv_set_option_string(m_mpv, "vo", "libmpv");', '''    if (mpv_set_option_string(m_mpv, "config", "no") < 0 ||
        mpv_set_option_string(m_mpv, "load-scripts", "no") < 0 ||
        mpv_set_option_string(m_mpv, "ytdl", "no") < 0 ||
        mpv_set_option_string(m_mpv, "resume-playback", "no") < 0) {
        qFatal("QA could not disable mpv external settings");
    }
    mpv_set_option_string(m_mpv, "vo", "libmpv");'''),
    ("    const QFileInfo fileInfo(normalizedPath);", '''    const QFileInfo fileInfo(normalizedPath);
    if (fileInfo.canonicalFilePath() != QFileInfo(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH")).canonicalFilePath())
        return false;'''),
])
probe = Path(__file__).with_name("g1.inc").read_text(encoding="utf8")
edit("src/app/main.cpp", [
    ("int main(int argc, char *argv[]) {", '''#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

''' + probe + '''
int main(int argc, char *argv[]) {
    if (argc != 1 || qgetenv("NICONEON_QA_PROFILE") != "temporary")
        return 64;
    if (qEnvironmentVariableIsEmpty("NICONEON_G1_PROOF")) return 64;
    const QString clip = qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH");
    const QString scratch = qEnvironmentVariable("NICONEON_QA_WORK");
    QFile media(clip);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (scratch.isEmpty() || !QDir(scratch).exists() || QFileInfo(scratch).isSymLink() ||
        QFileInfo(clip).isSymLink() || QFileInfo(clip).fileName() != QStringLiteral("sm90001.mp4") ||
        QFileInfo(clip).canonicalPath() != QFileInfo(scratch).canonicalFilePath() ||
        !media.open(QIODevice::ReadOnly) || !hash.addData(&media))
        return 65;
    const bool local = qgetenv("NICONEON_G1_LOCAL") == "1";
    if (local ? (media.size() != 542416541 ||
                 QCryptographicHash::hash(hash.result(), QCryptographicHash::Sha256).toHex() !=
                     "0bc30d6410109e9d4402afe42fb5050069f3b467561f77b01578ca42bded23e1")
              : hash.result().toHex() != "CLIP_HASH_FROM_BUILD")
        return 65;
    media.close();
    QTemporaryDir profile(QDir(scratch).filePath(QStringLiteral("profile-XXXXXX")));
    if (!profile.isValid())
        return 66;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, profile.path());
    qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QSG_RHI_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QML_DISK_CACHE", "aot");
    qputenv("QML_DISK_CACHE_PATH", QFile::encodeName(scratch));
    qputenv("MESA_SHADER_CACHE_DISABLE", "true");
    qunsetenv("QML_FORCE_DISK_CACHE");
    qunsetenv("QSG_RHI_PIPELINE_CACHE_LOAD");
    qunsetenv("QSG_RHI_PIPELINE_CACHE_SAVE");
    qputenv("NICONEON_SYNTHETIC_COMMENTS", "ramp");
    qputenv("NICONEON_SYNTHETIC_DURATION_SEC", "12");
    qputenv("NICONEON_SYNTHETIC_BASE_PER_SEC", "3");
    qputenv("NICONEON_SYNTHETIC_MAX_PER_SEC", "3");
    qputenv("NICONEON_SYNTHETIC_RAMP_PER_SEC", "0");
    qputenv("NICONEON_MPV_AO", "null");'''),
    ('QStringLiteral("sh4869221b")', 'QStringLiteral("Niconeon-G1-QA")'),
    ('QStringLiteral("Niconeon"));', 'QStringLiteral("Niconeon-G1-QA"));'),
    ('''    options.fetch.cookie = qgetenv("NICONICO_COOKIE");
    if (options.fetch.cookie.isEmpty())
        options.fetch.cookie = qgetenv("NICONEON_NICONICO_COOKIE");
    niconeon::ApplicationController controller(options);''', '''    options.storePaths = niconeon::StorePaths{profile.filePath(QStringLiteral("data.db")),
                                              profile.filePath(QStringLiteral("comment-cache.db"))};
    niconeon::ApplicationController controller(options, nullptr, profile.filePath(QStringLiteral("settings.ini")));'''),
    ('''    bool exitOk = false;
    const int exitMs = qEnvironmentVariableIntValue("NICONEON_AUTO_EXIT_MS", &exitOk);
    if (exitOk && exitMs > 0)
        QTimer::singleShot(exitMs, &controller, &niconeon::ApplicationController::shutdown);
    const bool loadFailed = engine.rootObjects().isEmpty();''', '''    if (engine.rootObjects().isEmpty())
        return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window)
        return 1;
    window->setTitle(QStringLiteral("Niconeon — G1 QA"));

    qaSmoke(window, controller, clip);'''),
    ("    return loadFailed ? 1 : exitCode;", "    return exitCode;"),
])
import re
if not re.fullmatch('[a-f0-9]{64}',sys.argv[2]):
    sys.exit("Invalid fixture hash")
(root / "src/Cadence.hpp").write_bytes(Path(__file__).with_name("Cadence.hpp").read_bytes())
edit("src/app/main.cpp", [("CLIP_HASH_FROM_BUILD",sys.argv[2])])
edit("src/playback/MpvItem.cpp", [
    ('#include <QDebug>', '#include <QDebug>\n#include "Cadence.hpp"'),
    ('        mpv_render_context_render(m_state->renderContext, parameters);', '''        mpv_render_frame_info info{};
        if (mpv_render_context_get_info(m_state->renderContext, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) >= 0)
            cadence::row.flags = int(info.flags);
        cadence::row.status = mpv_render_context_render(m_state->renderContext, parameters);
        cadence::row.video = cadence::now();'''),
])
edit("src/danmaku/DanmakuRenderNodeItem.cpp", [
    ('#include <QColor>', '#include <QColor>\n#include "Cadence.hpp"'),
    ('    quint64 m_frameSequence = 0;', '''    quint64 m_frameSequence = 0;
    QVector<QVector<DanmakuRenderInstance>> qaPages;
    void qaDraw(int page, qsizetype count, bool instanced) {
        auto &r = cadence::row;
        r.overlay = cadence::now();
        r.sequence = m_frameSequence;
        r.quads += int(count);
        if (cadence::gpu.isEmpty())
            cadence::gpu = QString::fromLatin1(reinterpret_cast<const char*>(glGetString(GL_RENDERER))) +
                           QStringLiteral(" / ") + QString::fromLatin1(reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        if (qaPages.at(page).size() != count) qFatal("Unmatched page batch");
        r.consumer = qint64(m_spriteConsumerId);
        r.pub = m_frameSnapshot ? m_frameSnapshot->qaPublication : 0;
        qsizetype n = 0;
        r.positions.reserve(36);
        for (const auto &i : qaPages.at(page)) {
            cadence::cohort.insert(i.commentId);
            const auto it = m_sprites.constFind(i.spriteId);
            const auto &s = it.value();
            const bool inside = i.alpha > 0 && i.x < m_itemSize.width() && i.x+s.logicalSize.width()>0 &&
                                i.y < m_itemSize.height() && i.y+s.logicalSize.height()>0;
            const float x = instanced ? m_pageInstances.at(page).at(n).x : m_pageVertices.at(page).at(n*6).x;
            const float y = instanced ? m_pageInstances.at(page).at(n).y : m_pageVertices.at(page).at(n*6).y;
            if (r.positions.size() >= 36) qFatal("Unexpected diagnostic cohort");
            r.positions.append(cadence::Position{i.commentId,i.x,i.y,x,y,inside});
            ++n;
            if (inside) {
                ++r.visibleBounds;
                if (r.id.isEmpty() || i.commentId < r.id) { r.id = i.commentId; r.anchor = i.x; }
            }
        }
    }'''),
    ('    void buildAtlasInstances() {','    void buildAtlasInstances() {\n        qaPages = QVector<QVector<DanmakuRenderInstance>>(m_atlasPages.size());'),
    ('    void buildAtlasVertices() {','    void buildAtlasVertices() {\n        qaPages = QVector<QVector<DanmakuRenderInstance>>(m_atlasPages.size());'),
    ('            instances.push_back(InstanceData{','            qaPages[record.pageIndex].append(instance);\n            instances.push_back(InstanceData{'),
    ('            QVector<Vertex> &vertices = m_pageVertices[record.pageIndex];','            qaPages[record.pageIndex].append(instance);\n            QVector<Vertex> &vertices = m_pageVertices[record.pageIndex];'),
    ('glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());','glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());\n                        qaDraw(pageIndex, instances.size(), true);'),
    ('glDrawArrays(GL_TRIANGLES, 0, vertices.size());','glDrawArrays(GL_TRIANGLES, 0, vertices.size());\n                        qaDraw(pageIndex, vertices.size()/6, false);'),
])

# Record the existing pipeline, without introducing a posted event or changing
# the production timer, signal arguments, worker scheduling or draw order.
edit("src/app/ApplicationController.cpp", [
    ('void ApplicationController::playbackTick() {', '''void ApplicationController::playbackTick() {
    cadence::note("poll");'''),
    ('#include "app/ApplicationController.hpp"', '#include "app/ApplicationController.hpp"\n#include "Cadence.hpp"'),
])
edit("src/danmaku/DanmakuRenderFrame.hpp", [
    ('struct DanmakuRenderFrame {', 'struct DanmakuRenderFrame {\n    qint64 qaPublication = 0;'),
])
edit("src/danmaku/DanmakuSoAState.hpp", [
    ('struct DanmakuWorkerFrame {', 'struct DanmakuWorkerFrame {\n    qint64 qaEnter = 0, qaDone = 0;'),
])
edit("src/danmaku/DanmakuUpdateWorker.cpp", [
    ('#include "danmaku/DanmakuUpdateWorker.hpp"', '#include "danmaku/DanmakuUpdateWorker.hpp"\n#include "Cadence.hpp"'),
    ('    QVector<int> &rows = m_state.rows;', '    frame->qaEnter = cadence::now();\n    QVector<int> &rows = m_state.rows;'),
    ('        emit frameProcessed(frame);\n        return;', '        frame->qaDone = cadence::now();\n        emit frameProcessed(frame);\n        return;'),
    ('\n    emit frameProcessed(frame);\n}', '\n    frame->qaDone = cadence::now();\n    emit frameProcessed(frame);\n}'),
])
edit("src/danmaku/DanmakuController.cpp", [
    ('#include "danmaku/DanmakuController.hpp"', '#include "danmaku/DanmakuController.hpp"\n#include "Cadence.hpp"'),
    ('        m_items[row] = item;', '''        if (cadence::admitted.size()>=36) qFatal("Unexpected admission");
        item.qaBit = qint64(1) << cadence::admitted.size();
        cadence::admitted.append(item.commentId);
        m_items[row] = item;'''),
    ('    acceptedChangedRows.reserve(changedRows.size());', '    acceptedChangedRows.reserve(changedRows.size());\n    qint64 acceptedMask = 0;'),
    ('        acceptedChangedRows.push_back(row);','        acceptedMask |= item.qaBit;\n        acceptedChangedRows.push_back(row);'),
    ('    if (appendedAny) {', '''    if (appendedAny) {
        cadence::note("append", appendedRows.size(), playbackPositionMs);'''),
    ('    m_lastTickMs = now;\n\n    if (elapsedMs <= 0)', '''    m_lastTickMs = now;
    cadence::note("tick", elapsedMs, m_frameTimer.interval(), m_workerBusy, activeItemCount());

    if (elapsedMs <= 0)'''),
    ('        m_workerAccumulatedElapsedMs += elapsedMs;\n        if (m_workerBusy) {', '''        m_workerAccumulatedElapsedMs += elapsedMs;
        if (m_workerBusy) {
            cadence::note("busy", m_workerSeq);'''),
    ('    const bool enqueued = QMetaObject::invokeMethod(m_updateWorker, "processFrame"', '''    cadence::note("submit", frameInput->seq, elapsedMs, m_playbackPaused);
    const bool enqueued = QMetaObject::invokeMethod(m_updateWorker, "processFrame"'''),
    ('    if (!enqueued) {\n        m_workerBusy = false;', '''    if (!enqueued) {
        cadence::note("failed", m_workerSeq);
        m_workerBusy = false;'''),
    ('    if (frame->seq != m_workerSeq) {', '''    cadence::note("ack", frame->seq, m_workerSeq, frame->qaEnter, frame->qaDone);
    if (frame->seq != m_workerSeq) {
        cadence::note("stale", frame->seq, m_workerSeq);'''),
    ('    if (!acceptedChangedRows.isEmpty() || !acceptedRemoveRows.isEmpty() || compacted) {', '''    cadence::note("commit", frame->seq, acceptedChangedRows.size(), changedRows.size(), acceptedMask);
    cadence::motionSource = frame->seq;
    if (!acceptedChangedRows.isEmpty() || !acceptedRemoveRows.isEmpty() || compacted) {'''),
    ('    m_workerPendingDirtyRows.clear();\n    m_workerPendingRemovedRows.clear();\n    reclaimFrame(frame);',
     '    cadence::motionSource = 0;\n    m_workerPendingDirtyRows.clear();\n    m_workerPendingRemovedRows.clear();\n    reclaimFrame(frame);'),
    ('    m_renderSnapshot = newSnapshot;', '''    newSnapshot->qaPublication = cadence::lastPub =
        cadence::note("publish", cadence::motionSource, newSnapshot->instances.size());
    m_renderSnapshot = newSnapshot;'''),
    ('    if (changed)\n        emit renderSnapshotChanged();', '''    if (changed) {
        cadence::note("notify", ++cadence::notices, cadence::lastPub, 1);
        emit renderSnapshotChanged();
    }'''),
    ('\n    emit renderSnapshotChanged();\n    return true;', '''\n    cadence::note("notify", ++cadence::notices, cadence::lastPub, 1);
    emit renderSnapshotChanged();
    return true;'''),
    ('    if (snapshotChanged && emitSnapshotSignal) {', '''    if (snapshotChanged && emitSnapshotSignal) {
        cadence::note("notify", ++cadence::notices, cadence::lastPub, 0);'''),
])
edit("src/danmaku/DanmakuRenderNodeItem.cpp", [
    ('        connect(m_controller, &DanmakuController::renderSnapshotChanged, this,', '''        cadence::handled = cadence::notices;
        cadence::note("bind", cadence::handled);
        connect(m_controller, &DanmakuController::renderSnapshotChanged, this,'''),
    ('void DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged() {', '''void DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged() {
    cadence::note("update", ++cadence::handled, cadence::lastPub);'''),
    ('    Q_UNUSED(updatePaintNodeData)', '''    Q_UNUSED(updatePaintNodeData)
    ++cadence::row.paints;
    cadence::row.paint = cadence::now();'''),
])

edit("src/danmaku/DanmakuController.hpp", [
    ('    struct Item {','    struct Item {\n        qint64 qaBit = 0;'),
])
edit("src/danmaku/DanmakuRenderNodeItem.cpp", [
    ('        m_frameSnapshot = frame;', '''        m_frameSnapshot = frame;
        cadence::row.pub = frame ? frame->qaPublication : 0;
        cadence::row.consumer = qint64(m_spriteConsumerId);'''),
])

# All candidate code is staged only in the disposable Windows build tree.
qa = Path(__file__).parent
(root / "src/Phase.hpp").write_bytes((qa / "Phase.hpp").read_bytes())
edit("src/app/main.cpp", [
    ('#include "Cadence.hpp"', '#include "Phase.hpp"'),
    ('    if (qEnvironmentVariableIsEmpty("NICONEON_G1_PROOF")) return 64;',
     '''    if (qEnvironmentVariableIsEmpty("NICONEON_G1_PROOF")) return 64;
    cadence::selectArm(qgetenv("NICONEON_G1_ARM"));'''),
])
edit("src/danmaku/DanmakuController.hpp", [
    ('#include <QMutex>', '#include <QMutex>\n#include "Phase.hpp"'),
    ('    ~DanmakuController() override;', '''    ~DanmakuController() override;
    void qaBeforeSync();'''),
    ('    friend class DanmakuRasterHandoffTest;', '''    friend class DanmakuRasterHandoffTest;
    friend class PhaseWorkerTest;
    cadence::ReadyInbox m_qaInbox;
    cadence::PhaseClock m_qaClock;
    void qaMotion(qint64 stamp, bool timer);
    void qaResetClock();
    void qaConsume(bool atSync);'''),
])
edit("src/danmaku/DanmakuController.cpp", [
    ('''        connect(m_updateWorker, &DanmakuUpdateWorker::frameProcessed, this, &DanmakuController::handleWorkerFrame,
                Qt::QueuedConnection);''', '''        if (cadence::collectReady) {
            m_qaInbox.onWake = [this] { qaConsume(false); };
            connect(m_updateWorker, &DanmakuUpdateWorker::frameProcessed, m_updateWorker,
                    [inbox = &m_qaInbox](DanmakuWorkerFramePtr f) { inbox->publish(std::move(f)); },
                    Qt::DirectConnection);
        } else {
            connect(m_updateWorker, &DanmakuUpdateWorker::frameProcessed, this,
                    &DanmakuController::handleWorkerFrame, Qt::QueuedConnection);
        }'''),
    ('    m_playbackPaused = paused;', '    qaResetClock();\n    m_playbackPaused = paused;'),
    ('    m_playbackRate = normalized;', '    qaResetClock();\n    m_playbackRate = normalized;'),
    ('    m_targetFps = normalized;', '    qaResetClock();\n    m_targetFps = normalized;'),
    ('void DanmakuController::resetForSeek() {', 'void DanmakuController::resetForSeek() {\n    qaResetClock();'),
    ('    if (appendedAny) {', '''    if (appendedAny) {
        if (activeItemCount() == appendedRows.size()) qaResetClock();'''),
    ('void DanmakuController::onFrame() {', (qa / 'phase.inc').read_text()+'\nvoid DanmakuController::onFrame() {'),
    ('    cadence::note("tick", elapsedMs, m_frameTimer.interval(), m_workerBusy, activeItemCount());',
     '''    const bool phase = cadence::phaseClock && m_workerEnabled && m_updateWorker && !m_playbackPaused;
    cadence::note(phase ? "maintenance" : "tick", elapsedMs, m_frameTimer.interval(), m_workerBusy, activeItemCount());'''),
    ('        m_workerAccumulatedElapsedMs += elapsedMs;', '''        if (phase) {
            qaMotion(cadence::now(), true);
            maybeWritePerfLog(now);
            return;
        }
        m_workerAccumulatedElapsedMs += elapsedMs;'''),
])
edit("src/danmaku/DanmakuRenderNodeItem.cpp", [
    ('&DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged, Qt::QueuedConnection);',
     '''&DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged,
                cadence::immediateItem ? Qt::AutoConnection : Qt::QueuedConnection);'''),
])
(root / "tests/phase_worker_test.cpp").write_bytes((qa / "phase_worker_test.cpp").read_bytes())
with (root / "CMakeLists.txt").open("a", encoding="utf8",newline="\n") as out:
    out.write("""
find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
qt_add_executable(phase_worker_test tests/phase_worker_test.cpp)
target_link_libraries(phase_worker_test PRIVATE niconeon_render Qt6::Test)
""")
