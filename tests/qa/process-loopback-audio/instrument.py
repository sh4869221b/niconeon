"""Add only isolation and playback receipts to a disposable exact main tree."""

import sys
from pathlib import Path

root = Path(sys.argv[1])


def replace(path, changes):
    source = root / path
    text = source.read_text(encoding="utf-8")
    for original, changed in changes:
        if text.count(original) != 1:
            raise ValueError(f"expected one source anchor: {original}")
        text = text.replace(original, changed, 1)
    source.write_text(text, encoding="utf-8")


replace("src/app/main.cpp", [
    ("#include <QGuiApplication>", """#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSettings>"""),
    ("    niconeon::configureGraphicsEnvironment();", """    const QFileInfo clip(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH"));
    const auto privateDir = QDir(qEnvironmentVariable("NICONEON_AUDIO_QA_PRIVATE")).canonicalPath();
    if (qEnvironmentVariable("NICONEON_AUDIO_QA_GUARD") != "synthetic-process-loopback-v1" ||
        qEnvironmentVariable("NICONEON_MPV_AO") != "wasapi" || privateDir.isEmpty() ||
        QDir::current().canonicalPath() != privateDir || clip.canonicalPath() != privateDir || !clip.isFile() ||
        (clip.fileName() != "fixture-continuous.avi" && clip.fileName() != "fixture-gap.avi") ||
        QFileInfo::exists(QDir(privateDir).filePath("playback.log")))
        return 64;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, privateDir);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, privateDir);
    niconeon::configureGraphicsEnvironment();"""),
    ("""    options.fetch.cookie = qgetenv("NICONICO_COOKIE");
    if (options.fetch.cookie.isEmpty())
        options.fetch.cookie = qgetenv("NICONEON_NICONICO_COOKIE");""", """    options.memoryStore = true;"""),
])
replace("src/playback/MpvItem.cpp", [
    ("#include <QFileInfo>", "#include <QFile>\n#include <QFileInfo>"),
    ("namespace {\nvoid *getProcAddress", """namespace {
void qaAudioInitReceipt(const QByteArray &value) {
    QFile report(QDir(qEnvironmentVariable("NICONEON_AUDIO_QA_PRIVATE")).filePath("audio-init.log"));
    // Only static labels and libmpv status codes are recorded. Raw logs can
    // contain machine-specific output device names or file paths.
    if (report.size() >= 4096)
        return;
    if (!report.open(QIODevice::WriteOnly | QIODevice::Append) ||
        report.write(value + '\\n') != value.size() + 1)
        qFatal("Could not write the isolated audio initialization receipt");
}
void *getProcAddress"""),
    ('    mpv_set_option_string(m_mpv, "vo", "libmpv");', '''    for (const auto *option : {"config", "load-scripts", "save-position-on-quit", "gpu-shader-cache", "icc-cache"}) {
        if (mpv_set_option_string(m_mpv, option, "no") < 0)
            qFatal("Could not isolate libmpv option: %s", option);
    }
    mpv_set_option_string(m_mpv, "vo", "libmpv");'''),
    ("""    if (!audioOutput.isEmpty())
        mpv_set_option_string(m_mpv, "ao", audioOutput.constData());""", """    const auto audioOption = mpv_set_option_string(m_mpv, "ao", audioOutput.constData());
    qaAudioInitReceipt("ao-option-status=" + QByteArray::number(audioOption));
    if (audioOption < 0 || mpv_request_log_messages(m_mpv, "warn") < 0)
        qFatal("Could not configure the QA audio output and warning observer");"""),
    ("""        switch (event->event_id) {
        case MPV_EVENT_COMMAND_REPLY:""", """        if (event->event_id == MPV_EVENT_FILE_LOADED) {
            int64_t track = 0;
            const auto status = mpv_get_property(m_mpv, "aid", MPV_FORMAT_INT64, &track);
            qaAudioInitReceipt("file-loaded-selected-audio-track=" + QByteArray::number(status == 0 && track > 0));
        }
        if (event->event_id == MPV_EVENT_LOG_MESSAGE && event->data) {
            const auto *log = static_cast<const mpv_event_log_message *>(event->data);
            const QByteArray prefix(log->prefix);
            if (prefix == "ao/wasapi")
                qaAudioInitReceipt("wasapi-diagnostic-level=" + QByteArray::number(log->log_level));
            else if (prefix == "ao")
                qaAudioInitReceipt("audio-output-diagnostic-level=" + QByteArray::number(log->log_level));
        }
        switch (event->event_id) {
        case MPV_EVENT_COMMAND_REPLY:"""),
    ("""            m_positionMs = newPos;
            emit positionMsChanged();""", """            m_positionMs = newPos;
            emit positionMsChanged();
            QFile report(QDir(qEnvironmentVariable("NICONEON_AUDIO_QA_PRIVATE")).filePath("playback.log"));
            if (!report.open(QIODevice::WriteOnly | QIODevice::Append))
                qFatal("Could not write the isolated playback report");
            char *output = mpv_get_property_string(m_mpv, "current-ao");
            const auto actualOutput = output ? QByteArray(output) : QByteArray("-");
            if (output)
                mpv_free(output);
            const auto line = QByteArray::number(QCoreApplication::applicationPid()) + '\\t' +
                              QByteArray::number(newPos) + '\\t' + actualOutput + '\\n';
            if (report.write(line) != line.size())
                qFatal("Could not write the isolated playback receipt");"""),
    ("#include <QDebug>", "#include <QCoreApplication>\n#include <QDebug>"),
])
