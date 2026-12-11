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
    ('    mpv_set_option_string(m_mpv, "vo", "libmpv");', '''    for (const auto *option : {"config", "load-scripts", "save-position-on-quit", "gpu-shader-cache", "icc-cache"}) {
        if (mpv_set_option_string(m_mpv, option, "no") < 0)
            qFatal("Could not isolate libmpv option: %s", option);
    }
    mpv_set_option_string(m_mpv, "vo", "libmpv");'''),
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
