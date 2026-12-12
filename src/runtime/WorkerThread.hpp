#pragma once

#include <QDebug>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

namespace niconeon {
// One self-reaping owner per worker. The GUI holds a QPointer and keeps the
// event loop alive until destroyed(). No controller is captured by the join.
class WorkerThread final : public QThread {
  public:
    explicit WorkerThread(const QString &name) {
        setObjectName(name);
        connect(
            this, &QThread::finished, this,
            [this] {
                // finished() can precede worker deferred deletes and TLS cleanup.
                // Join on a pool thread, then retire the owner on its GUI affinity.
                QThreadPool::globalInstance()->start([this] {
                    if (wait())
                        deleteLater();
                    else
                        qCritical() << "Unable to join worker" << objectName();
                });
            },
            Qt::QueuedConnection);
    }

    static void watchShutdown(QThread *owner) {
        QTimer::singleShot(2000, owner, [owner] {
            qWarning() << "Still awaiting worker cleanup after 2000 ms" << owner->objectName();
        });
    }

  private:
    ~WorkerThread() override = default;
};
} // namespace niconeon
