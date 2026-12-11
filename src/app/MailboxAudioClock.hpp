#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <mpv/client.h>
#include <qt_windows.h>
#include <array>
#include <chrono>
#include <cmath>
#include <thread>

namespace niconeon::qa {

class MailboxAudioClock {
  public:
    bool start(mpv_handle *client) {
        LARGE_INTEGER frequency{};
        if (!client)
            return false;
        if (!QueryPerformanceFrequency(&frequency)) {
            mpv_destroy(client);
            return false;
        }
        m_frequency = frequency.QuadPart;
        m_worker = std::jthread([this, client](std::stop_token stop) { collect(stop, client); });
        return true;
    }

    QJsonObject finish() {
        if (m_worker.joinable()) {
            m_worker.request_stop();
            m_worker.join();
        }
        QJsonArray samples;
        for (qsizetype index = 0; index < m_count; ++index) {
            const auto &point = m_samples.at(index);
            samples.append(QJsonArray{point.requestedQpc, point.receivedQpc, point.mediaMs});
        }
        return {{"source", "mpv_async_requests"}, {"qpc_frequency", m_frequency},
                {"process_id", QCoreApplication::applicationPid()}, {"overflow", m_overflow},
                {"invalid_replies", m_invalid}, {"samples", samples}};
    }

  private:
    static qint64 nowQpc() {
        LARGE_INTEGER value{};
        return QueryPerformanceCounter(&value) ? value.QuadPart : -1;
    }

    void collect(std::stop_token stop, mpv_handle *client) {
        using Clock = std::chrono::steady_clock;
        auto next = Clock::now();
        const auto deadline = next + std::chrono::seconds(55);
        bool pending = false;
        qint64 requested = -1;
        while (!stop.stop_requested() && Clock::now() < deadline) {
            if (!pending && Clock::now() >= next) {
                next = Clock::now() + std::chrono::milliseconds(25);
                requested = nowQpc();
                pending = requested >= 0 && mpv_get_property_async(client, 1, "time-pos", MPV_FORMAT_DOUBLE) >= 0;
                if (!pending)
                    ++m_invalid;
            }
            const auto *event = mpv_wait_event(client, 0.010);
            if (event->event_id == MPV_EVENT_SHUTDOWN)
                break;
            if (event->event_id == MPV_EVENT_QUEUE_OVERFLOW) {
                m_overflow = true;
                break;
            }
            if (event->event_id != MPV_EVENT_GET_PROPERTY_REPLY || event->reply_userdata != 1 || !pending)
                continue;
            pending = false;
            const auto received = nowQpc();
            const auto *property = static_cast<mpv_event_property *>(event->data);
            if (event->error < 0 || !property || property->format != MPV_FORMAT_DOUBLE || !property->data ||
                received < requested || received - requested > m_frequency / 20) {
                ++m_invalid;
                continue;
            }
            const auto seconds = *static_cast<const double *>(property->data);
            if (!std::isfinite(seconds) || seconds < 0 || seconds > 3600) {
                ++m_invalid;
                continue;
            }
            if (m_count == qsizetype(m_samples.size())) {
                m_overflow = true;
                break;
            }
            m_samples.at(m_count++) = {requested, received, qRound64(seconds * 1000)};
            if (seconds >= 31)
                break;
        }
        mpv_destroy(client);
    }

    struct Sample {
        qint64 requestedQpc = 0, receivedQpc = 0, mediaMs = 0;
    };
    std::array<Sample, 2048> m_samples{};
    qsizetype m_count = 0;
    qint64 m_frequency = 0;
    int m_invalid = 0;
    bool m_overflow = false;
    std::jthread m_worker;
};

} // namespace niconeon::qa
