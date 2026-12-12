#include "app/CommentService.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSet>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <memory>
#include <windows.h>

using namespace niconeon;

namespace {
qint64 now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
quint64 cycles() {
    ULONG64 value = 0;
    return QueryThreadCycleTime(GetCurrentThread(), &value) ? value : 0;
}
struct Sample {
    qint64 sent[2]{}, start[2]{}, done[2]{}, delivered[2]{};
    quint64 cpu[2]{};
    int commands = 0, replies = 0;
};
bool seed(const QString &path, int regexCount) {
    const QString name = "fixture";
    const auto insert = [](const QSqlDatabase &db, int count, const QString &suffix) {
        QSqlQuery query(db);
        return count == 0 ||
               query.exec(QString("WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n WHERE x<%1) ")
                              .arg(count - 1) +
                          suffix);
    };
    bool ok;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        ok = db.open() &&
             insert(db, 10000 - regexCount,
                    "INSERT INTO ng_users(user_id,created_at) SELECT 'seed-'||x,'2026-01-01T00:00:00Z' FROM n") &&
             insert(
                 db, regexCount,
                 "INSERT INTO regex_filters(pattern,created_at) SELECT '^rule-'||x||'$','2026-01-01T00:00:00Z' FROM n");
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
}
bool dispatch(QEventLoop &loop) {
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { loop.exit(1); });
    timer.start(7000);
    return loop.exec() == 0;
}
} // namespace

class ProbeApp final : public QCoreApplication {
    Q_OBJECT
  signals:
    void marker();

  public:
    using QCoreApplication::QCoreApplication;
    std::atomic<QObject *> dispatcher{nullptr};
    std::atomic<std::shared_ptr<Sample>> measured;
    bool notify(QObject *receiver, QEvent *event) override {
        if (event->type() == QEvent::MetaCall &&
            QByteArrayView(receiver->metaObject()->className()).endsWith("CommentWorker")) {
            dispatcher.store(receiver);
            if (auto sample = measured.load(); sample && sample->commands < 2) {
                const int i = sample->commands++;
                const auto before = cycles();
                sample->start[i] = now();
                const bool result = QCoreApplication::notify(receiver, event);
                sample->done[i] = now();
                sample->cpu[i] = cycles() - before;
                return result;
            }
        }
        return QCoreApplication::notify(receiver, event);
    }
};

class HeldSnapshot : public QObject {
    Q_OBJECT
  public:
    QSemaphore in, release;
    bool timeout = false;
    int completed = 0;
    qsizetype entries = 0, reserved = 0;
    QSet<quintptr> buffers;
    QList<quintptr> order;
    bool shared = true;
  public slots:
    void pauseMutation() {
        in.release();
        timeout = !release.tryAcquire(1, 8000);
    }
    void count(const niconeon::FilterSnapshot &s) {
        entries += s.ngUsers.size() + s.regexFilters.size();
        reserved += s.ngUsers.capacity();
        shared &= !s.ngUsers.isDetached();
        const auto address = reinterpret_cast<quintptr>(s.ngUsers.constData());
        buffers.insert(address);
        order.append(address);
    }
    void ack() {
        ++completed;
    }
};

class Reservations final : public QObject {
    Q_OBJECT
  private slots:
    void backlog_data() {
        QTest::addColumn<bool>("cancel");
        QTest::newRow("deliver") << false;
        QTest::newRow("stop") << true;
    }
    void backlog() {
        QFETCH(bool, cancel);
        auto &app = *static_cast<ProbeApp *>(qApp);
        app.dispatcher = nullptr;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath("data.db");
        auto peer = Store::openWithPaths(path, temp.filePath("peer.db"));
        QVERIFY(peer && seed(path, 0));
        ServiceOptions options;
        options.storePaths = StorePaths{path, temp.filePath("local.db")};
        CommentService service(options);
        QEventLoop loop;
        auto init = connect(&service, &CommentService::filtersChanged, &loop, &QEventLoop::quit);
        QVERIFY(dispatch(loop));
        QVERIFY(service.listFilters() && dispatch(loop));
        disconnect(init);
        QTRY_COMPARE(service.queueDepth(), 0);
        auto *worker = app.dispatcher.load();
        QVERIFY(worker && worker->thread() != qApp->thread());
        QPointer<QThread> owner = worker->thread();
        QVERIFY((*peer)->removeNgUser("seed-0").value_or(false));
        QVERIFY((*peer)->addNgUser("new").value_or(std::nullopt));

        HeldSnapshot capture;
        auto tap = [&](const char *signal, const char *slot) {
            auto *type = worker->metaObject();
            for (int i = type->methodOffset(); i < type->methodCount(); ++i) {
                auto method = type->method(i);
                if (method.methodType() == QMetaMethod::Signal && method.name() == signal) {
                    auto *receiver = capture.metaObject();
                    return bool(connect(worker, method, &capture, receiver->method(receiver->indexOfSlot(slot)),
                                        Qt::DirectConnection));
                }
            }
            return false;
        };
        QVERIFY(tap("filtersChanged", "count(niconeon::FilterSnapshot)"));
        QVERIFY(tap("ngAdded", "pauseMutation()"));
        QVERIFY(tap("commandFinished", "ack()"));
        QList<quintptr> delivered;
        QList<int> depths;
        connect(&service, &CommentService::filtersChanged, &loop, [&](const FilterSnapshot &snapshot) {
            delivered.append(reinterpret_cast<quintptr>(snapshot.ngUsers.constData()));
            depths.append(service.queueDepth());
        });
        QSignalSpy stopped(&service, &CommentService::stopped);
        const auto resume = qScopeGuard([&] { capture.release.release(); });
        for (int i = 0; i < 15; ++i)
            QVERIFY(service.listFilters());
        QVERIFY(service.addNgUser("new"));
        for (int i = 0; i < 16; ++i)
            QVERIFY(service.listFilters());
        QVERIFY(!service.listFilters());
        QVERIFY(capture.in.tryAcquire(1, 4000));
        QCOMPARE(service.queueDepth(), 32);
        QCOMPARE(capture.completed, 15);
        QCOMPARE(capture.buffers.size(), 15);
        QCOMPARE(capture.entries, 150000);
        QVERIFY(capture.shared && delivered.isEmpty());
        const auto heldSlots = capture.reserved;
        auto done = std::make_shared<QSemaphore>();
        QVERIFY(QMetaObject::invokeMethod(worker, [done] { done->release(); }, Qt::QueuedConnection));
        if (cancel) {
            service.shutdown();
            QVERIFY(!service.listFilters());
        }
        capture.release.release();
        QVERIFY(done->tryAcquire(1, 4000));
        QVERIFY(!capture.timeout && delivered.isEmpty() && capture.shared);
        QCOMPARE(capture.completed, 32);
        QCOMPARE(service.queueDepth(), 32);
        const int expected = cancel ? 16 : 32;
        QCOMPARE(capture.order.size(), expected);
        QCOMPARE(capture.buffers.size(), expected);
        QVERIFY(capture.entries == expected * 10000 || capture.entries == expected * 10000 + (expected - 15));
        QVERIFY(capture.reserved >= capture.entries);
        QTRY_COMPARE(service.queueDepth(), 0);
        if (cancel) {
            QVERIFY(delivered.isEmpty());
        } else {
            QCOMPARE(delivered, capture.order);
            for (int i = 0; i < 32; ++i)
                QCOMPARE(depths.at(i), 32 - i);
            service.shutdown();
        }
        QTRY_COMPARE(stopped.size(), 1);
        QVERIFY(owner.isNull());
        qInfo().nospace() << "BACKLOG " << QTest::currentDataTag()
                          << " slots=32 waiting=16 active=1 posted=15 entries=150000 capacity=" << heldSlots
                          << " final_lists=" << capture.order.size() << " final_entries=" << capture.entries
                          << " final_capacity=" << capture.reserved << " distinct=" << capture.buffers.size()
                          << " ack=32 delivered=" << delivered.size() << " depth=0 retired=1";
    }
    void full_data() {
        QTest::addColumn<int>("regexCount");
        QTest::addColumn<QString>("operation");
        for (int n : {0, 9000}) {
            for (auto op : {"known", "duplicate", "insert"})
                QTest::addRow("%d-%s", n, op) << n << QString::fromLatin1(op);
        }
    }
    void full() {
        QFETCH(int, regexCount);
        QFETCH(QString, operation);
        auto &app = *static_cast<ProbeApp *>(qApp);
        const bool known = operation == "known", fresh = operation == "insert";
        // Recreate the same full local engine each time. No SQL seeding,
        // startup, probe warm-up, peer changes or join enters the timed path.
        for (int rep = -1; rep < 12; ++rep) {
            app.dispatcher = nullptr;
            QTemporaryDir temp;
            QVERIFY(temp.isValid());
            const auto path = temp.filePath("data.db");
            auto peer = Store::openWithPaths(path, temp.filePath("peer.db"));
            QVERIFY(peer && seed(path, regexCount));
            ServiceOptions options;
            options.storePaths = StorePaths{path, temp.filePath("local.db")};
            CommentService service(options);
            QEventLoop loop;
            QSignalSpy errors(&service, &CommentService::operationFailed), added(&service, &CommentService::ngAdded);
            connect(&service, &CommentService::warning, &loop, [&](const QString &message) {
                qWarning() << message;
                loop.exit(2);
            });
            auto sample = std::make_shared<Sample>();
            int reports = 0;
            qsizetype count = 0;
            bool hasNew = false, removed = false;
            connect(&service, &CommentService::filtersChanged, &loop, [&](const FilterSnapshot &value) {
                if (++reports <= 2) {
                    count = value.ngUsers.size() + value.regexFilters.size();
                    loop.quit();
                    return;
                }
                if (sample->replies < 2)
                    sample->delivered[sample->replies++] = now();
                count = value.ngUsers.size() + value.regexFilters.size();
                hasNew = value.ngUsers.contains("new");
                removed = !value.ngUsers.contains("seed-0");
            });
            QVERIFY(dispatch(loop));
            QVERIFY(service.listFilters() && dispatch(loop));
            auto *worker = app.dispatcher.load();
            QVERIFY(worker && worker->thread() != qApp->thread());
            QPointer<QThread> owner = worker->thread();
            QCOMPARE(count, MaxFilterEntries);
            QCOMPARE(reports, 2);
            if (!known) {
                QVERIFY((*peer)->removeNgUser("seed-0").value_or(false));
                if (!fresh)
                    QVERIFY((*peer)->addNgUser("new").value_or(std::nullopt));
            }
            const auto id = QString::fromLatin1(known ? "seed-1" : "new");
            // A FIFO marker after both commands publishes a fence to the GUI.
            connect(&app, &ProbeApp::marker, &loop, &QEventLoop::quit, Qt::QueuedConnection);
            app.measured.store(sample);
            sample->sent[0] = now();
            QVERIFY(service.addNgUser(id));
            sample->sent[1] = now();
            QVERIFY(service.listFilters());
            QVERIFY(QMetaObject::invokeMethod(
                worker,
                [&app] {
                    app.measured.store(nullptr);
                    emit app.marker();
                },
                Qt::QueuedConnection));
            QVERIFY(dispatch(loop));
            QCOMPARE(service.queueDepth(), 0);
            QCOMPARE(errors.size(), 0);
            QCOMPARE(added.size(), 1);
            QCOMPARE(qvariant_cast<AddNgUserResult>(added.first().first()).applied, fresh);
            QCOMPARE(hasNew, !known);
            QVERIFY(count == 10000 || (!known && count == 10001));
            QCOMPARE(removed, !known && count == 10000);
            QCOMPARE(sample->commands, 2);
            QCOMPARE(sample->replies, 2);
            for (int n = 0; n < 2; ++n) {
                QVERIFY(sample->start[n] >= sample->sent[n] && sample->done[n] >= sample->start[n]);
                QVERIFY(sample->delivered[n] >= sample->start[n] && sample->cpu[n] > 0);
            }
            QVERIFY(sample->start[1] >= sample->done[0]);
            if (rep >= 0)
                qInfo().nospace() << "REFRESH " << QTest::currentDataTag() << " rep=" << rep << " count=" << count
                                  << " wait_ns=" << sample->start[0] - sample->sent[0]
                                  << " work_ns=" << sample->done[0] - sample->start[0] << " cycles=" << sample->cpu[0]
                                  << " gui_ns=" << sample->delivered[0] - sample->sent[0]
                                  << " next_wait_ns=" << sample->start[1] - sample->sent[1]
                                  << " next_work_ns=" << sample->done[1] - sample->start[1]
                                  << " next_gui_ns=" << sample->delivered[1] - sample->sent[1];
            connect(&service, &CommentService::stopped, &loop, &QEventLoop::quit);
            service.shutdown();
            QVERIFY(dispatch(loop));
            QVERIFY(owner.isNull());
        }
    }
};

int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    Reservations test;
    return QTest::qExec(&test, argc, argv);
}
#include "reservations.moc"
