#include "receipts.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

namespace qa {
inline bool prepare() {
    mode = qEnvironmentVariable("NICONEON_QA_ATLAS_MODE");
    rate = qEnvironmentVariableIntValue("NICONEON_SYNTHETIC_BASE_PER_SEC");
    const QFileInfo video(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH"));
    const QString output = qEnvironmentVariable("NICONEON_APP_PROFILE_OUTPUT");
    if (!QStringList{"pages8", "named8", "runs8", "logical8", "pages12", "named12", "logical12", "runs12"}.contains(
            mode) ||
        !video.isAbsolute() || !video.isFile() || video.fileName() != "sm90001.mp4" ||
        !QFileInfo(output).isAbsolute() || QFileInfo::exists(output) || (rate != 40 && rate != 400) ||
        qEnvironmentVariable("NICONEON_PERF_TEMP_PROFILE") != "1" ||
        qEnvironmentVariable("NICONEON_SYNTHETIC_COMMENTS") != "ramp" ||
        qEnvironmentVariable("NICONEON_SYNTHETIC_DURATION_SEC") != "30" ||
        qEnvironmentVariable("NICONEON_SYNTHETIC_RAMP_PER_SEC") != "0" ||
        qEnvironmentVariableIntValue("NICONEON_SYNTHETIC_MAX_PER_SEC") != rate ||
        qEnvironmentVariable("NICONEON_AUTO_EXIT_MS") != "48000" ||
        qEnvironmentVariable("NICONEON_DANMAKU_WORKER") != "on" ||
        qEnvironmentVariable("NICONEON_DANMAKU_RENDERER") != "atlas" ||
        qEnvironmentVariable("NICONEON_MPV_AO") != "null")
        return false;
    QFile clip(video.absoluteFilePath());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!clip.open(QIODevice::ReadOnly) || !hash.addData(&clip) ||
        hash.result().toHex() != "08146bc284b6aaf0d6975ce6b38e47e38e991dce09895a3a521953e5c2cbdc16")
        return false;
    qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QSG_RHI_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QML_DISK_CACHE", "aot");
    qunsetenv("QSG_RHI_PIPELINE_CACHE_LOAD");
    qunsetenv("QSG_RHI_PIPELINE_CACHE_SAVE");
    qunsetenv("QML_FORCE_DISK_CACHE");
    render.rows.reserve(8192);
    render.swaps.reserve(8192);
    start = now();
    return true;
}
} // namespace qa
