#include "app/CommentService.hpp"

#include <QCoreApplication>
#include <QSemaphore>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <atomic>
#include <memory>

using namespace niconeon;

class ProbeApp final : public QCoreApplication {
  public:
    using QCoreApplication::QCoreApplication;
    std::atomic<QObject *> dispatcher{nullptr};
    bool notify(QObject *receiver, QEvent *event) override {
        if (!dispatcher.load() && event->type() == QEvent::MetaCall &&
            QByteArrayView(receiver->metaObject()->className()).endsWith("CommentWorker"))
            dispatcher.store(receiver);
        return QCoreApplication::notify(receiver, event);
    }
};

namespace {
bool seed(const QString &path) {
    const QString name = "fixture";
    bool ok = false;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        ok = db.open() &&
             QSqlQuery(db).exec(
                 "WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n WHERE x<9997) "
                 "INSERT INTO ng_users(user_id,created_at) SELECT 'seed-'||x, '2026-01-01T00:00:00Z' FROM n");
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
}
} // namespace

class Reservations final : public QObject {
    Q_OBJECT
  private slots:
    void pending_data() {
        QTest::addColumn<bool>("duplicate");
        QTest::newRow("duplicate") << true;
        QTest::newRow("insert") << false;
    }
    void pending() {
        QFETCH(bool, duplicate);
        auto &app = *static_cast<ProbeApp *>(qApp);
        app.dispatcher = nullptr;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath("test.db");
        auto peer = Store::openWithPaths(path, temp.filePath("peer.db"));
        QVERIFY(peer);
        QVERIFY(seed(path));
        QVERIFY((*peer)->insertRegexFilter("^fixture$"));

        ServiceOptions config;
        config.storePaths = StorePaths{path, temp.filePath("local.db")};
        CommentService service(config);
        QSignalSpy stopped(&service, &CommentService::stopped), added(&service, &CommentService::ngAdded),
            errors(&service, &CommentService::operationFailed), undone(&service, &CommentService::ngUndone);
        qsizetype last = 0, peak = 0, total = 0;
        int reports = 0;
        FilterSnapshot current;
        connect(&service, &CommentService::filtersChanged, &service, [&](const FilterSnapshot &snapshot) {
            current = snapshot;
            last = snapshot.ngUsers.size() + snapshot.regexFilters.size();
            peak = std::max(peak, last);
            total += last;
            ++reports;
        });
        QTRY_COMPARE(reports, 1);
        QCOMPARE(last, MaxFilterEntries - 1);
        QVERIFY(service.addNgUser("own"));
        QTRY_COMPARE(reports, 2);
        QTRY_COMPARE(service.queueDepth(), 0);
        QCOMPARE(last, MaxFilterEntries);
        QCOMPARE(added.size(), 1);
        const auto own = qvariant_cast<AddNgUserResult>(added.takeFirst().first());
        QVERIFY(own.applied && !own.undoToken.isEmpty());
        auto *worker = app.dispatcher.load();
        QVERIFY(worker && worker->thread() != qApp->thread());
        QPointer<QThread> owner(worker->thread());
        constexpr int slotsCount = 32;
        for (int i = 0; i < slotsCount; ++i) {
            auto removed = (*peer)->removeNgUser(QString("seed-%1").arg(i));
            QVERIFY(removed && *removed);
            if (duplicate) {
                auto newId = (*peer)->addNgUser(QString("new-%1").arg(i));
                QVERIFY(newId && newId->has_value());
            }
        }
        reports = 0;
        total = peak = 0;
        for (int i = 0; i < slotsCount; ++i)
            QVERIFY(service.addNgUser(QString("new-%1").arg(i)));
        QVERIFY(!service.listFilters());
        QCOMPARE(service.queueDepth(), slotsCount);
        // A real dispatcher marker after all 32 operations. No GUI delivery yet.
        auto published = std::make_shared<QSemaphore>();
        QVERIFY(QMetaObject::invokeMethod(worker, [published] { published->release(); }, Qt::QueuedConnection));
        QVERIFY(published->tryAcquire(1, 15000));
        QCOMPARE(reports, 0);
        QCOMPARE(service.queueDepth(), slotsCount);
        QTRY_COMPARE(service.queueDepth(), 0);
        QCOMPARE(service.highWaterMark(), slotsCount);
        QCOMPARE(reports, slotsCount);
        QCOMPARE(added.size(), slotsCount);
        QCOMPARE(errors.size(), 0);
        const auto db = (*peer)->loadFilters();
        QVERIFY(db);
        QCOMPARE(db->ngUsers.size() + db->regexFilters.size(), MaxFilterEntries);
        QCOMPARE(current.regexFilters.size(), 1);
        for (int i = 0; i < slotsCount; ++i) {
            const auto result = qvariant_cast<AddNgUserResult>(added[i].first());
            QCOMPARE(result.applied, !duplicate);
            QCOMPARE(result.undoToken.isEmpty(), duplicate);
            QVERIFY(current.ngUsers.contains(QString("new-%1").arg(i)));
        }
        const auto finalCount = last, peakCount = peak, sum = total;
        const auto latest = qvariant_cast<AddNgUserResult>(added.last().first());
        QVERIFY(service.undoLastNg(duplicate ? own.undoToken : latest.undoToken));
        QTRY_COMPARE(undone.size(), 1);
        QVERIFY(qvariant_cast<UndoNgResult>(undone.first().first()).restored);
        QTRY_COMPARE(service.queueDepth(), 0);
        service.shutdown();
        QTRY_COMPARE(stopped.size(), 1);
        QVERIFY(owner.isNull());
        QCOMPARE(service.queueDepth(), 0);
        qInfo().nospace() << "RESERVATION " << QTest::currentDataTag() << " pending=32 db=10000 peak=" << peakCount
                          << " final=" << finalCount << " total=" << sum << " undo=1 retired=1";
        QVERIFY2(peakCount <= MaxFilterEntries && sum <= slotsCount * MaxFilterEntries,
                 "filter snapshots exceed the aggregate reservation");
    }
};

int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    Reservations test;
    return QTest::qExec(&test, argc, argv);
}
#include "reservations.moc"
