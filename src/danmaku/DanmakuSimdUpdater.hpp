#pragma once

#include <QString>
#include <QtGlobal>
#include <span>

enum class DanmakuSimdMode {
    Auto,
    Scalar,
    Avx2,
};

class DanmakuSimdUpdater {
  public:
    static DanmakuSimdMode parseMode(const QString &raw);
    static QString modeName(DanmakuSimdMode mode);
    static DanmakuSimdMode resolveMode(DanmakuSimdMode requested);

    static constexpr size_t blockRows = 128;
    static void updatePositions(std::span<qreal> x, std::span<const qreal> speed, std::span<const quint8> movableMask,
                                qreal movementFactor, std::span<quint8> changedMask, DanmakuSimdMode mode);

  private:
    static bool hasAvx2Runtime();
};
