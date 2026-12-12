"""Build the QA app from a clean, disposable copy of the exact main tree."""
from pathlib import Path
import subprocess
import sys

root = Path(sys.argv[1])
git = ["git", "-C", str(root)]
if (
    subprocess.check_output(git + ["rev-parse", "HEAD"], text=True).strip()
    != "727bf9e1e750d6e5174a1c7d17c698e4f3e89f49"
    or subprocess.check_output(git + ["branch", "--show-current"], text=True).strip()
    or subprocess.check_output(git + ["status", "--porcelain"])
):
    sys.exit("Expected a clean detached 727bf9e1 worktree")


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
    void qaDraw(int page, qsizetype count) {
        auto &r = cadence::row;
        r.overlay = cadence::now();
        r.sequence = m_frameSequence;
        r.quads += int(count);
        if (cadence::gpu.isEmpty())
            cadence::gpu = QString::fromLatin1(reinterpret_cast<const char*>(glGetString(GL_RENDERER))) +
                           QStringLiteral(" / ") + QString::fromLatin1(reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        if (qaPages.at(page).size() != count) qFatal("Unmatched page batch");
        for (const auto &i : qaPages.at(page)) {
            cadence::cohort.insert(i.commentId);
            const auto it = m_sprites.constFind(i.spriteId);
            const auto &s = it.value();
            if (i.alpha > 0 && i.x < m_itemSize.width() && i.x+s.logicalSize.width()>0 &&
                i.y < m_itemSize.height() && i.y+s.logicalSize.height()>0) {
                ++r.visibleBounds;
                if (r.id.isEmpty() || i.commentId < r.id) { r.id = i.commentId; r.anchor = i.x; }
            }
        }
    }'''),
    ('    void buildAtlasInstances() {','    void buildAtlasInstances() {\n        qaPages = QVector<QVector<DanmakuRenderInstance>>(m_atlasPages.size());'),
    ('    void buildAtlasVertices() {','    void buildAtlasVertices() {\n        qaPages = QVector<QVector<DanmakuRenderInstance>>(m_atlasPages.size());'),
    ('            instances.push_back(InstanceData{','            qaPages[record.pageIndex].append(instance);\n            instances.push_back(InstanceData{'),
    ('            QVector<Vertex> &vertices = m_pageVertices[record.pageIndex];','            qaPages[record.pageIndex].append(instance);\n            QVector<Vertex> &vertices = m_pageVertices[record.pageIndex];'),
    ('glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());','glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());\n                        qaDraw(pageIndex, instances.size());'),
    ('glDrawArrays(GL_TRIANGLES, 0, vertices.size());','glDrawArrays(GL_TRIANGLES, 0, vertices.size());\n                        qaDraw(pageIndex, vertices.size()/6);'),
])
