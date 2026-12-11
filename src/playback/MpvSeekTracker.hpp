#pragma once

#include <QtTypes>
#include <utility>

// The application issues absolute seeks on one libmpv client. A tagged command
// reply precedes execution of that seek, but does not mean playback has restarted.
class MpvSeekTracker {
  public:
    void start(quint64 request) {
        m_request = request;
        m_phase = Phase::Reply;
    }

    void cancel() {
        m_request = 0;
        m_phase = Phase::Idle;
    }

    // Return true for a terminal failure of the current request.
    bool reply(quint64 request, bool succeeded) {
        if (m_phase != Phase::Reply || request != m_request)
            return false;
        if (!succeeded) {
            cancel();
            return true;
        }
        m_phase = Phase::Seek;
        return false;
    }

    void seeking() {
        if (m_phase == Phase::Seek || m_phase == Phase::Position)
            m_phase = Phase::Restart;
    }

    void restarted() {
        if (m_phase == Phase::Restart)
            m_phase = Phase::Position;
    }

    void fileBoundary() {
        // openFile() cancels old requests on submission. A queued file event
        // before this request's reply can belong to that preceding load.
        if (m_phase != Phase::Reply)
            cancel();
    }

    quint64 takeLandedRequest() {
        if (m_phase != Phase::Position)
            return 0;
        m_phase = Phase::Idle;
        return std::exchange(m_request, 0);
    }

  private:
    enum class Phase { Idle, Reply, Seek, Restart, Position };
    quint64 m_request = 0;
    Phase m_phase = Phase::Idle;
};
