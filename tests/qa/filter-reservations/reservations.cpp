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

// psapi needs Win32 types from windows.h first.
#include <psapi.h>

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

struct ProcessFootprint {
    quint64 commit, working, peak;
};
ProcessFootprint sampleMemory() {
    PROCESS_MEMORY_COUNTERS_EX state{};
    state.cb = sizeof(state);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&state), sizeof(state)))
        qFatal("GetProcessMemoryInfo failed");
    return {state.PrivateUsage, state.WorkingSetSize, state.PeakWorkingSetSize};
}

class Reservations final : public QObject {
    Q_OBJECT
  private slots:
    void measured_data() {
        QTest::addColumn<QString>("statement");
        QTest::newRow("same") << QString();
        QTest::newRow("last") << QString("UPDATE regex_filters SET pattern='^edit-8999$' WHERE id=9000");
        QTest::newRow("all") << QString("UPDATE regex_filters SET pattern=replace(pattern,'rule','edit')");
        QTest::newRow("invalid") << QString("UPDATE regex_filters SET pattern='(' WHERE id=9000");
    }
    void measured() {
        QFETCH(QString, statement);
        const QByteArray tag = QTest::currentDataTag();
        const bool invalid = tag == "invalid";
        auto &app = *static_cast<ProbeApp *>(qApp);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath("data.db");
        auto peer = Store::openWithPaths(path, temp.filePath("peer.db"));
        QVERIFY(peer && seed(path, 9000));
        ServiceOptions options;
        options.storePaths = StorePaths{path, temp.filePath("local.db")};
        CommentService service(options);
        QEventLoop loop;
        QSignalSpy errors(&service, &CommentService::operationFailed), added(&service, &CommentService::ngAdded);
        connect(&service, &CommentService::warning, &loop, [&](const QString &msg) {
            qWarning() << msg;
            loop.exit(2);
        });
        auto warm = connect(&service, &CommentService::filtersChanged, &loop, &QEventLoop::quit);
        QVERIFY(dispatch(loop));
        QVERIFY(service.listFilters() && dispatch(loop));
        disconnect(warm);
        QTRY_COMPARE(service.queueDepth(), 0);
        auto *worker = app.dispatcher.load();
        QVERIFY(worker && worker->thread() != qApp->thread());
        QPointer<QThread> owner = worker->thread();
        QVERIFY((*peer)->removeNgUser("seed-0").value_or(false));
        if (!statement.isEmpty()) {
            {
                auto db = QSqlDatabase::addDatabase("QSQLITE", "edit");
                db.setDatabaseName(path);
                QVERIFY(db.open());
                QSqlQuery change(db);
                QVERIFY(change.exec(statement));
                QCOMPARE(change.numRowsAffected(), tag == "all" ? 9000 : 1);
            }
            QSqlDatabase::removeDatabase("edit");
        }
        auto sample = std::make_shared<Sample>();
        qsizetype lists = 0, entries = 0, capacityBytes = 0;
        QSet<quintptr> buffers;
        bool valid = true;
        connect(&service, &CommentService::filtersChanged, &loop, [&](const FilterSnapshot &value) {
            ++lists;
            entries += value.ngUsers.size() + value.regexFilters.size();
            capacityBytes +=
                value.ngUsers.capacity() * sizeof(QString) + value.regexFilters.capacity() * sizeof(RegexFilter);
            buffers.insert(reinterpret_cast<quintptr>(value.ngUsers.constData()));
            buffers.insert(reinterpret_cast<quintptr>(value.regexFilters.constData()));
            valid &= value.ngUsers.size() == 1000 && value.regexFilters.size() == 9000 &&
                     value.ngUsers.contains("new") == !invalid && value.ngUsers.contains("seed-0") == invalid;
            if (!value.regexFilters.isEmpty()) {
                valid &= value.regexFilters.first().pattern == (tag == "all" ? "^edit-0$" : "^rule-0$");
                valid &= value.regexFilters.last().pattern ==
                         ((tag == "last" || tag == "all") ? "^edit-8999$" : "^rule-8999$");
            }
        });
        auto fence = std::make_shared<QSemaphore>();
        auto base = sampleMemory(), high = base;
        int polls = 0;
        app.measured.store(sample);
        sample->sent[0] = now();
        QVERIFY(service.addNgUser("new"));
        sample->sent[1] = now();
        for (int i = 1; i < 32; ++i)
            QVERIFY(service.listFilters());
        QVERIFY(!service.listFilters());
        QVERIFY(QMetaObject::invokeMethod(
            worker,
            [fence, &app] {
                app.measured.store(nullptr);
                fence->release();
            },
            Qt::QueuedConnection));
        // Withhold GUI delivery solely in this fixture. Sample process counters until
        // every worker command has posted its result or failure and acknowledgement.
        while (!fence->tryAcquire(1, 2)) {
            auto current = sampleMemory();
            high.commit = std::max(high.commit, current.commit);
            high.working = std::max(high.working, current.working);
            ++polls;
            QVERIFY(now() - sample->sent[0] < 15000000000LL);
        }
        const auto elapsed = now() - sample->sent[0];
        const auto pending = sampleMemory();
        high.commit = std::max(high.commit, pending.commit);
        high.working = std::max(high.working, pending.working);
        QCOMPARE(lists, 0);
        QCOMPARE(service.queueDepth(), 32);
        QCOMPARE(sample->commands, 2);
        QVERIFY(sample->done[0] <= sample->start[1] && sample->start[0] >= sample->sent[0]);
        QTRY_COMPARE(service.queueDepth(), 0);
        const auto drained = sampleMemory();
        QCOMPARE(errors.size(), int(invalid));
        if (invalid)
            QVERIFY(errors.first().at(1).toString().contains("invalid regex:"));
        QCOMPARE(added.size(), int(!invalid));
        QCOMPARE(lists, invalid ? 31 : 32);
        QCOMPARE(entries, lists * 10000);
        QCOMPARE(buffers.size(), 2 * lists);
        QVERIFY(valid);
        auto users = (*peer)->listNgUsers();
        QVERIFY(users && users->contains("new") == !invalid);
        connect(&service, &CommentService::stopped, &loop, &QEventLoop::quit);
        service.shutdown();
        QVERIFY(dispatch(loop));
        QVERIFY(!owner);
        const auto retired = sampleMemory();
        qInfo().nospace() << "MEM " << tag.constData() << " admitted=32 lists=" << lists << " rows=" << entries
                          << " vectors=" << buffers.size() << " cap_bytes=" << capacityBytes
                          << " work_ns=" << sample->done[0] - sample->start[0]
                          << " next_wait_ns=" << sample->start[1] - sample->sent[1] << " fence_ns=" << elapsed
                          << " cycles=" << sample->cpu[0] << " polls=" << polls << " base_private=" << base.commit
                          << " high_private=" << high.commit << " pending_private=" << pending.commit
                          << " drain_private=" << drained.commit << " retired_private=" << retired.commit
                          << " base_ws=" << base.working << " high_ws=" << high.working
                          << " pending_ws=" << pending.working << " drain_ws=" << drained.working
                          << " retired_ws=" << retired.working << " process_peak_ws=" << retired.peak
                          << " rollback=" << int(invalid) << " depth=0 gone=1";
    }
};
int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    Reservations test;
    return QTest::qExec(&test, argc, argv);
}
#include "reservations.moc"
