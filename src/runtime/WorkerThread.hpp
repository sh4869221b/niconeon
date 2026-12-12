#pragma once

#include <QCoreApplication>
#include <QDebug>
#include <QPointer>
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
        connect(this, &QThread::finished, this, &WorkerThread::scheduleJoin, Qt::QueuedConnection);
    }

    static void watchShutdown(QThread *owner) {
        QTimer::singleShot(2000, owner, [owner] {
            qWarning() << "Still awaiting worker cleanup after 2000 ms" << owner->objectName();
        });
    }

  private:
    // Runs only on the GUI affinity, including retries. A busy global pool
    // must not keep an already finished worker (and the window) alive.
    void scheduleJoin() {
        static QPointer<QThreadPool> joins;
        if (!joins) {
            joins = new QThreadPool(QCoreApplication::instance());
            joins->setMaxThreadCount(2); // one lane each for comment and motion
        }
        // finished() precedes deferred deletion and TLS cleanup. Keep just
        // one join per owner. A stalled cleanup yields its place in the FIFO
        // to later owners, including after direct controller destruction.
        joins->start([this] {
            if (wait(100))
                deleteLater();
            else
                QMetaObject::invokeMethod(this, &WorkerThread::scheduleJoin, Qt::QueuedConnection);
        });
    }

    ~WorkerThread() override = default;
};
} // namespace niconeon
