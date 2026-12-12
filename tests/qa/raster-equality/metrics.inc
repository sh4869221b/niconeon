// Test-only, canonical per-scanline comparisons. Never inspect uninitialized padding.
#include <QColorSpace>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <array>

namespace PixelAudit {
using Upload = DanmakuSpriteUpload;
constexpr auto layout = QImage::Format_RGBA8888_Premultiplied;

QString digest(QByteArrayView bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject describe(const Upload &u) {
    const auto &im = u.image;
    QJsonObject obj{{"null", im.isNull()},
                    {"id", qint64(u.spriteId)},
                    {"logical", QJsonArray{u.logicalSize.width(), u.logicalSize.height()}},
                    {"size", QJsonArray{im.width(), im.height()}},
                    {"stride", qint64(im.bytesPerLine())},
                    {"format", int(im.format())},
                    {"dpr", im.devicePixelRatio()},
                    {"spaceValid", im.colorSpace().isValid()},
                    {"dpm", QJsonArray{im.dotsPerMeterX(), im.dotsPerMeterY()}},
                    {"offset", QJsonArray{im.offset().x(), im.offset().y()}}};
    if (im.isNull() || im.format() != layout)
        return obj;
    QByteArray rgba, alpha, rgb;
    int ink = 0, partial = 0, invalid = 0;
    QRect box;
    for (int y = 0; y < im.height(); ++y) {
        const auto *p = im.constScanLine(y);
        rgba.append(reinterpret_cast<const char *>(p), 4 * im.width());
        for (int x = 0; x < im.width(); ++x, p += 4) {
            alpha.append(char(p[3]));
            rgb.append(reinterpret_cast<const char *>(p), 3);
            invalid += std::max({p[0], p[1], p[2]}) > p[3];
            if (p[3]) {
                ++ink;
                partial += p[3] < 255;
                box |= QRect(x, y, 1, 1);
            }
        }
    }
    obj.insert("ink", ink);
    obj.insert("partial", partial);
    obj.insert("invalidPremul", invalid);
    obj.insert("inkBox", QJsonArray{box.x(), box.y(), box.width(), box.height()});
    obj.insert("rgba", digest(rgba));
    obj.insert("a", digest(alpha));
    obj.insert("rgb", digest(rgb));
    return obj;
}

QJsonObject compare(const QString &test, int index, const Upload &actual, const Upload &reference) {
    const auto &a = actual.image;
    const auto &b = reference.image;
    const bool sameImage = a == b;
    const bool dpr = a.devicePixelRatio() == b.devicePixelRatio();
    const bool logical = actual.logicalSize == reference.logicalSize;
    QJsonObject row{{"test", test},
                    {"index", index},
                    {"actual", describe(actual)},
                    {"reference", describe(reference)},
                    {"imageEqual", sameImage},
                    {"dprEqual", dpr},
                    {"logicalEqual", logical},
                    {"spaceEqual", a.colorSpace() == b.colorSpace()},
                    {"geometryEqual", a.size() == b.size()},
                    {"formatEqual", a.format() == b.format()},
                    {"strideEqual", a.bytesPerLine() == b.bytesPerLine()},
                    {"dotsEqual", a.dotsPerMeterX() == b.dotsPerMeterX() && a.dotsPerMeterY() == b.dotsPerMeterY()},
                    {"equal", sameImage && logical && dpr && !a.isNull() && a.format() == layout &&
                                  actual.spriteId == reference.spriteId}};
    if (a.size() == b.size() && !a.isNull() && a.format() == layout && b.format() == layout) {
        int changed = 0, alpha = 0, rgb = 0, coverage = 0, transparent = 0, black = 0, white = 0, maxAbs = 0;
        std::array<int, 4> channels{};
        int lo = 255, hi = -255;
        QRect diff;
        for (int y = 0; y < a.height(); ++y) {
            const auto *ap = a.constScanLine(y);
            const auto *bp = b.constScanLine(y);
            for (int x = 0; x < a.width(); ++x, ap += 4, bp += 4) {
                bool color = false, whiteDiff = false;
                for (int ch = 0; ch < 4; ++ch) {
                    int delta = int(ap[ch]) - bp[ch];
                    if (delta) {
                        ++channels[ch];
                        maxAbs = std::max(maxAbs, std::abs(delta));
                        lo = std::min(lo, delta);
                        hi = std::max(hi, delta);
                        color |= ch < 3;
                    }
                    // Device grid, 1:1 premultiplied source-over on opaque black/white.
                    if (ch < 3)
                        whiteDiff |=
                            std::min(255, int(ap[ch]) + 255 - ap[3]) != std::min(255, int(bp[ch]) + 255 - bp[3]);
                }
                if (!color && ap[3] == bp[3])
                    continue;
                ++changed;
                diff |= QRect(x, y, 1, 1);
                rgb += color;
                alpha += ap[3] != bp[3];
                coverage += (ap[3] != 0) != (bp[3] != 0);
                transparent += !ap[3] && !bp[3];
                black += color;
                white += whiteDiff;
            }
        }
        row.insert("changed", changed);
        row.insert("channels", QJsonArray{channels[0], channels[1], channels[2], channels[3]});
        row.insert("deltaRange", QJsonArray{changed ? lo : 0, changed ? hi : 0});
        row.insert("maxAbs", maxAbs);
        row.insert("box", QJsonArray{diff.x(), diff.y(), diff.width(), diff.height()});
        row.insert("alpha", alpha);
        row.insert("rgb", rgb);
        row.insert("coverage", coverage);
        row.insert("bothTransparent", transparent);
        row.insert("black", black);
        row.insert("white", white);
    }
    qInfo().noquote() << "PIXEL_AUDIT" << QJsonDocument(row).toJson(QJsonDocument::Compact);
    return row;
}
} // namespace PixelAudit
