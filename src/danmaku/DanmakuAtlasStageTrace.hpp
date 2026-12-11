#pragma once

#include <QHash>
#include <QString>
#include <QVector>
#include <QtGlobal>
#include <utility>

// Bench-only trace for a fixed no-seek, one-node, unique-sprite trial. A changed
// identity or a re-entry is a diagnostic failure rather than a guessed join.
class DanmakuAtlasStageTrace {
  public:
    enum class Stage { ImageAbsent, WaitingForPlacement, Placed, OtherBackend };
    struct Entry {
        quint32 sprite = 0;
        quint64 node = 0;
        qsizetype lastSync = 0;
        qint64 activeAt = 0;
        qint64 queuedAt = 0;
        qint64 handedAt = 0;
        qint64 receivedAt = 0;
        qint64 residentAt = 0;
        qint64 firstUnplacedAt = 0;
        qint64 lastUnplacedAt = 0;
        qint64 submittedAt = 0;
        Stage lastStage = Stage::ImageAbsent;
    };
    struct Result {
        bool enabled = false;
        quint64 nodes = 0;
        quint64 invalid = 0;
        quint64 dropped = 0;
        quint64 fallbackPasses = 0;
        QVector<qint64> syncTimes;
        QHash<QString, Entry> rows;
    };
    static constexpr qsizetype Capacity = 65536;
    static constexpr qsizetype SyncCapacity = 32768;

    explicit DanmakuAtlasStageTrace(qsizetype capacity = Capacity) : m_capacity(capacity) {
        m_result.enabled = true;
    }

    qsizetype beginSync(quint64 &node, qint64 now) {
        if (m_finished)
            return 0;
        if (!node)
            node = ++m_result.nodes;
        if (m_result.syncTimes.size() == SyncCapacity) {
            ++m_result.dropped;
            return 0;
        }
        m_result.syncTimes.push_back(now);
        return m_result.syncTimes.size();
    }

    void observe(qsizetype sync, quint64 node, const QString &id, quint32 sprite, Stage stage, qint64 queued,
                 qint64 handed, qint64 received) {
        if (m_finished || !sync)
            return;
        if (id.isEmpty() || !sprite) {
            ++m_result.invalid;
            return;
        }
        auto entry = m_result.rows.find(id);
        const auto now = m_result.syncTimes[sync - 1];
        if (entry == m_result.rows.end()) {
            if (m_result.rows.size() >= m_capacity) {
                ++m_result.dropped;
                return;
            }
            Entry initial;
            initial.sprite = sprite;
            initial.node = node;
            initial.lastSync = sync - 1;
            initial.activeAt = now;
            entry = m_result.rows.insert(id, initial);
        }
        if (entry->node != node || entry->sprite != sprite || entry->lastSync + 1 != sync ||
            (received && (!queued || queued > handed || handed > received || received > now)) ||
            (entry->receivedAt && received != entry->receivedAt)) {
            ++m_result.invalid;
            return;
        }
        entry->lastSync = sync;
        entry->lastStage = stage;
        if (received && !entry->receivedAt) {
            entry->queuedAt = queued;
            entry->handedAt = handed;
            entry->receivedAt = received;
        }
        if (stage == Stage::Placed && !entry->residentAt)
            entry->residentAt = now;
        if (stage == Stage::WaitingForPlacement) {
            if (!entry->firstUnplacedAt)
                entry->firstUnplacedAt = now;
            entry->lastUnplacedAt = now;
        }
    }

    void submit(const QString &id, quint32 sprite, qint64 at) {
        if (m_finished)
            return;
        const auto entry = m_result.rows.find(id);
        if (entry == m_result.rows.end() || entry->sprite != sprite || !entry->residentAt ||
            entry->lastStage != Stage::Placed || entry->residentAt > at) {
            ++m_result.invalid;
            return;
        }
        if (!entry->submittedAt)
            entry->submittedAt = at;
    }

    void fallbackPass() {
        if (!m_finished)
            ++m_result.fallbackPasses;
    }

    void overflowedBatch() {
        if (!m_finished)
            ++m_result.dropped;
    }

    Result finish() {
        m_finished = true;
        return std::move(m_result);
    }

  private:
    qsizetype m_capacity;
    Result m_result;
    bool m_finished = false;
};
