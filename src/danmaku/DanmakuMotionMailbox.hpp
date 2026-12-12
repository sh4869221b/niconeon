#pragma once

#include "danmaku/DanmakuSoAState.hpp"

#include <QHash>
#include <algorithm>
#include <atomic>
#include <memory>

// GUI-owned. Only the epoch counter is shared with a worker that may outlive the controller.
class DanmakuMotionMailbox {
  public:
    static constexpr int maxRows = 4608;
    static constexpr int maxEdits = 512;
    static constexpr qsizetype maxPayloadBytes = maxRows * sizeof(DanmakuWorkerRowState);
    static_assert(maxEdits * (sizeof(DanmakuWorkerRowState) + sizeof(int)) <= maxPayloadBytes);

    void invalidate() {
        ++*epoch;
        edits.clear();
        replace = true;
        elapsedMs = 0;
    }

    void record(int row, bool removed) {
        if (replace)
            return;
        const auto it = edits.find(row);
        if (it != edits.end()) {
            // Row numbers can be reused. Remove the old incarnation before the latest upsert.
            it.value() |= removed;
            ++coalesced;
        } else if (edits.size() < maxEdits) {
            edits.insert(row, removed);
        } else {
            edits.clear();
            replace = true;
            ++overflows;
        }
    }

    template <class ReadRow> DanmakuWorkerSyncBatch snapshot(int slotsCount, int active, ReadRow read) const {
        Q_ASSERT(active <= maxRows);
        DanmakuWorkerSyncBatch batch;
        batch.fullReset = replace;
        batch.upsertRows.reserve(replace ? active : edits.size());
        const auto append = [&](int row) {
            const auto state = read(row);
            if (state.row >= 0)
                batch.upsertRows.append(state);
        };
        if (replace) {
            for (int row = 0; row < slotsCount; ++row)
                append(row);
        } else {
            auto rows = edits.keys();
            std::sort(rows.begin(), rows.end());
            for (int row : rows) {
                if (edits.value(row))
                    batch.removeRows.append(row);
                append(row);
            }
        }
        return batch;
    }

    void submitted(qsizetype bytes) {
        requestPeakBytes = std::max(requestPeakBytes, bytes);
        edits.clear();
        replace = false;
        elapsedMs = 0;
    }

    const std::shared_ptr<std::atomic<quint64>> epoch = std::make_shared<std::atomic<quint64>>(0);
    QHash<int, bool> edits;
    bool replace = false;
    bool fallback = false;
    int elapsedMs = 0;
    qsizetype requestPeakBytes = 0;
    qsizetype replyPeakBytes = 0;
    quint64 coalesced = 0;
    quint64 overflows = 0;
    quint64 stale = 0;
    quint64 fallbackFrames = 0;
};
