"""Prepare disposable trees only. Never point this at a development checkout."""
import hashlib
from pathlib import Path
import subprocess
import sys

player, tools = map(Path, sys.argv[1:])
audio = tools / 'process-loopback-audio'
subprocess.run([sys.executable, str(audio / 'instrument.py'), str(player), '--level-probe'], check=True)


def change(path, edits):
    text = path.read_text(encoding='utf8')
    for left, right, new in edits:
        if text.count(left) != 1 or (right and text.count(right) != 1):
            raise RuntimeError('instrumentation anchor mismatch: ' + left)
        start = text.index(left)
        end = text.index(right, start) if right else start + len(left)
        text = text[:start] + new + text[end:]
    path.write_bytes(text.encode('utf8'))
    print(path.name, hashlib.sha256(path.read_bytes()).hexdigest())


# The only playback input must be byte-identical to a numbered synthetic control.
change(player / 'src/app/main.cpp', [
    ('#include <QDir>', '', '#include <QCryptographicHash>\n#include <QDir>'),
    ('    QSettings::setDefaultFormat', '', '''    if (argc != 1 || clip.isSymLink() || clip.size() != 17873612 ||
        qgetenv("NICONEON_AUTO_EXIT_MS") != "18000" || qgetenv("QT_DISABLE_SHADER_DISK_CACHE") != "1" ||
        qgetenv("QML_DISK_CACHE") != "aot")
        return 64;
    QFile input(clip.absoluteFilePath());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto expected = clip.fileName() == "fixture-continuous.avi"
        ? "3297a5e5df19fdc5708cec73532ff1dd64b29623cdcac3f249c5475156ce30d1"
        : "72250de5dea9324533f569750aba1fe6059a64e36b4173f9b9be4e3ae766631d";
    if (!input.open(QIODevice::ReadOnly) || !hash.addData(&input) || hash.result().toHex() != expected)
        return 65;
    input.close();
    QSettings::setDefaultFormat'''),
])
change(player / 'src/playback/MpvItem.cpp', [
    ('    const QFileInfo fileInfo(normalizedPath);', '', '''    const QFileInfo fileInfo(normalizedPath);
    if (fileInfo.canonicalFilePath() != QFileInfo(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH")).canonicalFilePath())
        return false;'''),
])

# Keep the pinned acquisition, Job membership, 180-symbol detector, clock and
# packet code. Exclude the unused five-ms tone analyzer and its output.
change(audio / 'capture.cpp', [
    ('    require(arm == L"coded-wasapi", "clock experiment accepts only the generated renderer");', '',
     '    require(arm.empty(), "this observer accepts only the private application");'),
    ('struct Channel {', 'class AudioSummary {', ''),
    ('        bins.reserve(', '    }\n\n    bool add(', ''),
    ('        const auto *pcm = ', '        return true;\n    }\n\n#ifdef NICONEON_AUDIO_CLOCK', '        m_total += frames;\n'),
    ('    std::vector<Bin> bins;\n', '', ''),
    ('    Channel channelSummary', '    std::uint64_t m_total = 0;', ''),
    ('    std::ofstream bins(', '    std::ofstream capture(', ''),
    ('    bins.close();\n', '', ''),
    ('packets && bins && capture', '', 'packets && capture'),
    ('constexpr unsigned binFrames = ', 'constexpr unsigned captureLimitMs', ''),
    (' << ",\\"bin_frames\\":" << binFrames', '', ''),
])
