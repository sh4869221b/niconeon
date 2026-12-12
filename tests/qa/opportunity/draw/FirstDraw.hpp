#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"
#include <array>
#include <atomic>
#include <limits>
#include <memory>

// Single-use diagnostic. A completed image can arrive between scene-graph sync
// and draw. No GUI or render thread waits for a worker, paints text, or borrows
// the other thread's QObject. The GUI still validates and acknowledges the job.
// One permit for one admitted, bounded batch, never reused across generations.
class FirstDraw {
  public:
    static constexpr int kMax = 8;
    static constexpr qint64 kBytes = 512 * 1024;
    struct Shape {
        QSize logical, pixels;
        qreal dpr = 0;
        bool operator==(const Shape &) const = default;
    };
    struct Key {
        DanmakuSpriteId sprite = 0;
        int index = 0;
        Shape expected;
    };
    struct Admission {
        std::array<Key, kMax> keys{};
        int count = 0;
        quint64 consumer = 0;
    };

    // Worker. Only implicit shares of the real, immutable premultiplied
    // images. Metadata is immutable even when the GUI closes the handles.
    bool publish(const QVector<DanmakuSpriteUpload> &images) {
        if (images.isEmpty() || images.size() > kMax)
            return false;
        qint64 left = kBytes;
        for (const auto &u : images) {
            if (u.spriteId || u.image.isNull() || u.image.sizeInBytes() > left ||
                u.image.format() != QImage::Format_RGBA8888_Premultiplied)
                return false;
            left -= u.image.sizeInBytes();
        }
        if (m_issued.test_and_set(std::memory_order_relaxed))
            return false;
        for (const auto &u : images) {
            m_shape[m_count] = {u.logicalSize, u.image.size(), u.image.devicePixelRatio()};
            m_images[m_count++] = u.image;
        }
        quint64 open = kBuilding;
        if (m_state.compare_exchange_strong(open, kPublished, std::memory_order_release))
            return true;
        clearImages(); // canceled while building
        return false;
    }

    // GUI. A winning renderer already owns acceptance on that exact
    // consumer, even if GL work is still in flight. Never spin or block.
    quint64 close() {
        const quint64 previous = m_state.exchange(kClosed, std::memory_order_acq_rel);
        if (previous == kPublished)
            clearImages();
        return previous < kPublished ? previous : 0;
    }

    // Render side. Validate only plain immutable dimensions before claiming.
    // Once the GUI wins the CAS race the normal pipeline remains the sole owner.
    bool take(const Admission &a, quint64 consumer, QVector<DanmakuSpriteUpload> &out) {
        if (m_state.load(std::memory_order_acquire) != kPublished || !consumer ||
            consumer >= kPublished || a.consumer != consumer || a.count != m_count || !out.isEmpty())
            return false;
        unsigned seen = 0;
        for (int i = 0; i < m_count; ++i) {
            const auto &k = a.keys[i];
            if (!k.sprite || k.index < 0 || k.index >= m_count || (seen & (1u << k.index)) ||
                k.expected != m_shape[k.index])
                return false;
            seen |= 1u << k.index;
            for (int j = 0; j < i; ++j)
                if (a.keys[j].sprite == k.sprite)
                    return false;
        }
        out.reserve(m_count);
        quint64 ready = kPublished;
        if (!m_state.compare_exchange_strong(ready, consumer, std::memory_order_acq_rel))
            return false;
        for (int i = 0; i < m_count; ++i) {
            const auto &k = a.keys[i];
            out.append({k.sprite, k.expected.logical, std::move(m_images[k.index])});
        }
        return true;
    }

  private:
    static constexpr quint64 kBuilding = 0, kClosed = std::numeric_limits<quint64>::max(),
                             kPublished = kClosed - 1;
    static_assert(std::atomic<quint64>::is_always_lock_free);
    void clearImages() {
        for (int i = 0; i < m_count; ++i)
            m_images[i] = {};
    }
    std::atomic_flag m_issued{};
    std::atomic<quint64> m_state{kBuilding};
    int m_count = 0;
    std::array<Shape, kMax> m_shape{};
    std::array<QImage, kMax> m_images{};
};

struct FirstDrawTicket {
    std::shared_ptr<FirstDraw> offer;
    FirstDraw::Admission admission;
};
