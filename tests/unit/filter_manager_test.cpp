#include "filters/FilterManager.hpp"

#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <atomic>
#include <thread>

using namespace niconeon;

namespace {
class ExternalDatabase {
  public:
    explicit ExternalDatabase(const QString &path) {
        db.setDatabaseName(path);
        db.open();
    }
    ~ExternalDatabase() {
        db.close();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
    }
    bool exec(const QString &statement) {
        QSqlQuery query(db);
        return query.exec(statement);
    }

  private:
    const QString name = QUuid::createUuid().toString();
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
};

bool executeExternal(const QString &path, const QString &statement) {
    ExternalDatabase database(path);
    return database.exec(statement);
}
} // namespace

class FilterManagerTest : public QObject {
    Q_OBJECT
  private slots:
    void ngAndRegexBehavior() {
        FilterEngine engine;
        QVERIFY(engine.addRegexFilter({1, QStringLiteral("hello"), QDateTime::currentDateTimeUtc()}));
        engine.addNgUser(QStringLiteral("u1"));
        QCOMPARE(engine.shouldHide({QStringLiteral("c1"), 100, QStringLiteral("u1"), QStringLiteral("anything")})
                     .value_or(false),
                 true);
        QCOMPARE(engine.shouldHide({QStringLiteral("c2"), 100, QStringLiteral("u2"), QStringLiteral("hello world")})
                     .value_or(false),
                 true);
        QCOMPARE(engine.shouldHide({QStringLiteral("c3"), 100, QStringLiteral("u2"), QStringLiteral("other")})
                     .value_or(true),
                 false);
        QVERIFY(!engine.addRegexFilter({2, QStringLiteral("("), QDateTime::currentDateTimeUtc()}));
        QCOMPARE(engine.listRegexFilters().size(), 1);
        QVERIFY(engine.addRegexFilter({3, QStringLiteral("^\\w+$"), QDateTime::currentDateTimeUtc()}));
        QCOMPARE(engine.shouldHide({QStringLiteral("jp"), 0, QStringLiteral("u2"), QStringLiteral("日本語")})
                     .value_or(false),
                 true);
    }

    void regexLeadingOptionsRetainTheirMeaning() {
        for (const auto &pattern : {QStringLiteral("(?i)^hello$"), QStringLiteral("(?x)^ h e l l o $"),
                                    QStringLiteral("(*UTF)^hello$"), QStringLiteral("(*LIMIT_MATCH=1000)^hello$")}) {
            auto compiled = FilterEngine::compileRegex(pattern);
            QVERIFY2(compiled, qPrintable(pattern));
            QVERIFY(compiled->match(QStringLiteral("hello")).hasMatch());
        }
        auto insensitive = FilterEngine::compileRegex(QStringLiteral("(?i)^hello$"));
        QVERIFY(insensitive->match(QStringLiteral("HELLO")).hasMatch());
        auto lowerLimit = FilterEngine::compileRegex(QStringLiteral("(*LIMIT_MATCH=1)^(a+)+$"));
        QVERIFY(lowerLimit);
        QVERIFY(!lowerLimit->match(QString(16000, QLatin1Char('a')) + QLatin1Char('!')).isValid());
    }

    void regexResourceFailureIsExplicitAndNgStillWins() {
        FilterEngine engine;
        QVERIFY(engine.addRegexFilter({7, QStringLiteral("^(a+)+$"), QDateTime::currentDateTimeUtc()}));
        const CommentEvent hostile{QStringLiteral("c"), 0, QStringLiteral("u"),
                                   QString(16000, QLatin1Char('a')) + QLatin1Char('!')};
        const auto failed = engine.shouldHide(hostile);
        QVERIFY(!failed);
        QVERIFY(failed.error().message.contains(QStringLiteral("regex filter 7 execution failed")));
        engine.addNgUser(QStringLiteral("u"));
        QCOMPARE(engine.shouldHide(hostile).value_or(false), true);
    }

    void regexCancellationDoesNotBecomeNonMatch() {
        FilterEngine engine;
        QVERIFY(engine.addRegexFilter({1, QStringLiteral("not present"), QDateTime::currentDateTimeUtc()}));
        const auto result = engine.shouldHide({QStringLiteral("c"), 0, QStringLiteral("u"), QStringLiteral("text")},
                                              [] { return true; });
        QVERIFY(!result);
        QVERIFY(result.error().message.contains(QStringLiteral("interrupted")));
    }

    void onlyLatestSuccessfulAdditionCanBeUndone() {
        auto opened = Store::openMemory();
        QVERIFY(opened);
        auto store = std::move(*opened);
        FilterManager manager(*store);
        QVERIFY(manager.initialize());
        auto first = manager.addNgUser(QStringLiteral("u1"));
        QVERIFY(first && first->applied && !first->undoToken.isEmpty());
        auto second = manager.addNgUser(QStringLiteral("u2"));
        QVERIFY(second && second->applied);
        QVERIFY(!manager.undoLastNg(QStringLiteral("wrong"))->restored);
        QVERIFY(!manager.undoLastNg(first->undoToken)->restored);
        auto duplicate = manager.addNgUser(QStringLiteral("u2"));
        QVERIFY(duplicate && !duplicate->applied && duplicate->undoToken.isEmpty());
        auto undone = manager.undoLastNg(second->undoToken);
        QVERIFY(undone && undone->restored);
        QCOMPARE(undone->userId.value(), QStringLiteral("u2"));
        QVERIFY(!manager.undoLastNg(second->undoToken)->restored);
        QCOMPARE(manager.snapshot().ngUsers, QStringList{QStringLiteral("u1")});
        QCOMPARE(store->listNgUsers().value(), QStringList{QStringLiteral("u1")});
    }

    void sharedDatabaseDuplicateSynchronizesWithoutTakingUndoOwnership() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto firstStore = Store::openWithPath(path);
        auto secondStore = Store::openWithPath(path);
        QVERIFY(firstStore && secondStore);
        FilterManager first(**firstStore), second(**secondStore);
        QVERIFY(first.initialize());
        QVERIFY(second.initialize());

        auto firstAdd = first.addNgUser(QStringLiteral("shared"));
        QVERIFY(firstAdd && firstAdd->applied && !firstAdd->undoToken.isEmpty());
        auto secondAdd = second.addNgUser(QStringLiteral("second"));
        QVERIFY(secondAdd && secondAdd->applied && !secondAdd->undoToken.isEmpty());
        QVERIFY(!second.engine().containsNgUser(QStringLiteral("shared")));

        auto duplicate = second.addNgUser(QStringLiteral("shared"));
        QVERIFY(duplicate);
        auto duplicateUndo = second.undoLastNg(duplicate->undoToken);
        QVERIFY(duplicateUndo);
        auto usersAfterDuplicateUndo = (*firstStore)->listNgUsers();
        QVERIFY(usersAfterDuplicateUndo && usersAfterDuplicateUndo->contains(QStringLiteral("shared")));
        QVERIFY(!duplicateUndo->restored);
        QVERIFY(!duplicate->applied);
        QVERIFY(duplicate->undoToken.isEmpty());
        QVERIFY(second.engine().containsNgUser(QStringLiteral("shared")));
        auto previousUndo = second.undoLastNg(secondAdd->undoToken);
        QVERIFY(previousUndo && previousUndo->restored);
        QCOMPARE((*firstStore)->listNgUsers().value(), QStringList{QStringLiteral("shared")});
        auto ownerUndo = first.undoLastNg(firstAdd->undoToken);
        QVERIFY(ownerUndo && ownerUndo->restored);
    }

    void staleUndoCannotRemoveAnotherInstancesReplacement() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto firstStore = Store::openWithPath(path);
        auto secondStore = Store::openWithPath(path);
        QVERIFY(firstStore && secondStore);
        FilterManager first(**firstStore), second(**secondStore);
        QVERIFY(first.initialize());
        QVERIFY(second.initialize());

        const auto user = QStringLiteral("shared");
        auto original = first.addNgUser(user);
        QVERIFY(original && original->applied && !original->undoToken.isEmpty());
        auto duplicate = second.addNgUser(user);
        QVERIFY(duplicate && !duplicate->applied && duplicate->undoToken.isEmpty());
        QVERIFY(second.engine().containsNgUser(user));
        auto removed = second.removeNgUser(user);
        QVERIFY(removed && removed->removed);
        auto replacement = second.addNgUser(user);
        QVERIFY(replacement && replacement->applied && !replacement->undoToken.isEmpty());
        QVERIFY(replacement->undoToken != original->undoToken);

        auto staleUndo = first.undoLastNg(original->undoToken);
        QVERIFY(staleUndo);
        QCOMPARE((*secondStore)->listNgUsers().value(), QStringList{user});
        QVERIFY(!staleUndo->restored);
        QVERIFY(first.engine().containsNgUser(user));
        QVERIFY(!first.undoLastNg(original->undoToken)->restored);
        auto undoReplacement = second.undoLastNg(replacement->undoToken);
        QVERIFY(undoReplacement && undoReplacement->restored);
        QVERIFY(!second.engine().containsNgUser(user));
        QVERIFY((*secondStore)->listNgUsers()->isEmpty());
    }

    void duplicateSynchronizesWhileAWriterHasTheLock_data() {
        QTest::addColumn<bool>("deletePending");
        QTest::newRow("writer holds lock") << false;
        QTest::newRow("writer has uncommitted delete") << true;
    }

    void duplicateSynchronizesWhileAWriterHasTheLock() {
        QFETCH(bool, deletePending);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto firstStore = Store::openWithPath(path);
        auto secondStore = Store::openWithPath(path);
        QVERIFY(firstStore && secondStore);
        FilterManager first(**firstStore), second(**secondStore);
        QVERIFY(first.initialize());
        QVERIFY(second.initialize());
        const auto user = QStringLiteral("u1");
        const CommentEvent comment{QStringLiteral("c1"), 0, user, QStringLiteral("text")};
        QVERIFY(!first.engine().shouldHide(comment).value_or(true));
        auto registration = second.addNgUser(user);
        QVERIFY(registration && registration->applied);

        ExternalDatabase writer(path);
        QVERIFY(writer.exec(QStringLiteral("BEGIN IMMEDIATE")));
        if (deletePending)
            QVERIFY(writer.exec(QStringLiteral("DELETE FROM ng_users WHERE user_id='u1'")));
        // Hold the lock until the duplicate operation returns. The reader still sees committed data.
        auto duplicate = first.addNgUser(user);
        QVERIFY2(duplicate, duplicate ? "" : qPrintable(duplicate.error().message));
        QVERIFY(!duplicate->applied);
        QVERIFY(duplicate->undoToken.isEmpty());
        QVERIFY(first.engine().shouldHide(comment).value_or(false));
        QVERIFY(writer.exec(QStringLiteral("COMMIT")));

        if (deletePending) {
            QVERIFY((*firstStore)->listNgUsers()->isEmpty());
            auto replacement = first.addNgUser(user);
            QVERIFY(replacement && replacement->applied && !replacement->undoToken.isEmpty());
            QVERIFY(!second.undoLastNg(registration->undoToken)->restored);
            QVERIFY(first.undoLastNg(replacement->undoToken)->restored);
        } else {
            QVERIFY(second.undoLastNg(registration->undoToken)->restored);
        }
    }

    void initializationUsesOneSnapshotWhileAWriterReplacesFilters() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto store = Store::openWithPath(path);
        QVERIFY(store);
        QVERIFY((*store)->addNgUser(QStringLiteral("protected"))->has_value());
        const CommentEvent comment{QStringLiteral("c1"), 0, QStringLiteral("protected"), QStringLiteral("hidden")};

        std::atomic<int> swaps = 0;
        std::atomic<bool> writeFailed = false;
        std::jthread writer([&](std::stop_token stop) {
            ExternalDatabase database(path);
            bool useRegex = true;
            while (!stop.stop_requested()) {
                const auto insert = useRegex ? QStringLiteral("INSERT INTO regex_filters(pattern,created_at) "
                                                              "VALUES('^hidden$','2024-01-01T00:00:00Z')")
                                             : QStringLiteral("INSERT INTO ng_users(user_id,created_at) "
                                                              "VALUES('protected','2024-01-01T00:00:00Z')");
                const auto remove =
                    useRegex ? QStringLiteral("DELETE FROM ng_users") : QStringLiteral("DELETE FROM regex_filters");
                if (!database.exec(QStringLiteral("BEGIN IMMEDIATE")) || !database.exec(insert) ||
                    !database.exec(remove) || !database.exec(QStringLiteral("COMMIT"))) {
                    writeFailed = true;
                    return;
                }
                useRegex = !useRegex;
                ++swaps;
            }
        });
        QTRY_VERIFY(swaps > 0 || writeFailed);
        QVERIFY(!writeFailed);
        const int initialSwaps = swaps.load();
        FilterManager manager(**store);
        for (int attempt = 0; attempt < 2000; ++attempt) {
            QVERIFY(manager.initialize());
            QVERIFY(manager.engine().shouldHide(comment).value_or(false));
            const auto snapshot = manager.snapshot();
            QCOMPARE(snapshot.ngUsers.size() + snapshot.regexFilters.size(), 1);
        }
        writer.request_stop();
        writer.join();
        QVERIFY(!writeFailed);
        QVERIFY(swaps > initialSwaps);
    }

    void sharedDatabaseNewInsertionGetsUndoWithStaleLocalFilter() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto firstStore = Store::openWithPath(path);
        auto secondStore = Store::openWithPath(path);
        QVERIFY(firstStore && secondStore);
        FilterManager first(**firstStore), second(**secondStore);
        QVERIFY(first.initialize());
        QVERIFY(first.addNgUser(QStringLiteral("shared")));
        QVERIFY(second.initialize());
        auto removed = first.removeNgUser(QStringLiteral("shared"));
        QVERIFY(removed && removed->removed);
        QVERIFY(second.engine().containsNgUser(QStringLiteral("shared")));

        auto reinserted = second.addNgUser(QStringLiteral("shared"));
        QVERIFY(reinserted && reinserted->applied && !reinserted->undoToken.isEmpty());
        auto undone = second.undoLastNg(reinserted->undoToken);
        QVERIFY(undone && undone->restored);
        QVERIFY(!second.engine().containsNgUser(QStringLiteral("shared")));
        QVERIFY((*firstStore)->listNgUsers()->isEmpty());
    }

    void removalClearsMatchingUndoAndListsAreSorted() {
        auto opened = Store::openMemory();
        QVERIFY(opened);
        auto store = std::move(*opened);
        FilterManager manager(*store);
        QVERIFY(manager.initialize());
        QVERIFY(manager.addNgUser(QStringLiteral("z")));
        auto latest = manager.addNgUser(QStringLiteral("a"));
        QVERIFY(latest);
        QCOMPARE(manager.snapshot().ngUsers, (QStringList{QStringLiteral("a"), QStringLiteral("z")}));
        auto removed = manager.removeNgUser(QStringLiteral("a"));
        QVERIFY(removed && removed->removed);
        QCOMPARE(removed->userId, QStringLiteral("a"));
        QVERIFY(!manager.undoLastNg(latest->undoToken)->restored);
        QVERIFY(!manager.removeNgUser(QStringLiteral("missing"))->removed);
    }

    void regexValidationPrecedesPersistence() {
        auto opened = Store::openMemory();
        QVERIFY(opened);
        auto store = std::move(*opened);
        FilterManager manager(*store);
        QVERIFY(manager.initialize());
        auto invalid = manager.addRegexFilter(QStringLiteral("("));
        QVERIFY(!invalid);
        QVERIFY(invalid.error().message.startsWith(QStringLiteral("invalid regex:")));
        QVERIFY(store->listRegexFilters()->isEmpty());
        auto first = manager.addRegexFilter(QStringLiteral("hello"));
        auto second = manager.addRegexFilter(QStringLiteral("goodbye"));
        QVERIFY(first && second && *first < *second);
        QCOMPARE(manager.snapshot().regexFilters[0].filterId, *first);
        QVERIFY(*manager.removeRegexFilter(*first));
        QVERIFY(!*manager.removeRegexFilter(*first));
        QCOMPARE(manager.snapshot().regexFilters.size(), 1);
    }

    void stagedRegexReuseRequiresAnIdenticalSnapshot() {
        const auto time = QDateTime::currentDateTimeUtc();
        const QVector<RegexFilter> baseline{{1, "^first$", time}, {2, "^second$", time}};
        FilterEngine live, staged;
        QVERIFY(live.replace({"old"}, baseline));
        QVERIFY(staged.replace({"new"}, baseline, &live));
        QVERIFY(staged.containsNgUser("new") && !staged.containsNgUser("old"));
        QCOMPARE(staged.listRegexFilters(), baseline);
        QVERIFY(staged.removeRegexFilter(1));
        QCOMPARE(live.listRegexFilters(), baseline);

        auto changed = baseline;
        changed.last().pattern = "(";
        QVERIFY(!staged.replace({"bad"}, changed, &live));
        QVERIFY(staged.containsNgUser("new") && !staged.containsNgUser("bad"));
        changed.last().pattern = "^fresh$";
        QVERIFY(staged.replace({}, changed, &live));
        QVERIFY(staged.shouldHide({"id", 0, "u", "fresh"}).value_or(false));
        QVERIFY(!staged.shouldHide({"id", 0, "u", "second"}).value_or(true));
        changed = baseline;
        changed.last().createdAt = time.addSecs(1);
        QVERIFY(staged.replace({}, changed, &live));
        QCOMPARE(staged.listRegexFilters(), changed);
        changed = baseline;
        changed.swapItemsAt(0, 1);
        QVERIFY(staged.replace({}, changed, &live));
        QCOMPARE(staged.listRegexFilters(), changed);
        QCOMPARE(live.listRegexFilters(), baseline);
    }

    void fullEngineReconcilesNgBeforePublishing_data() {
        QTest::addColumn<bool>("duplicate");
        QTest::newRow("read-only duplicate") << true;
        QTest::newRow("new registration") << false;
    }

    void fullEngineReconcilesNgBeforePublishing() {
        QFETCH(bool, duplicate);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto first = Store::openWithPath(path);
        auto peer = Store::openWithPath(path);
        QVERIFY(first && peer);
        QVERIFY(executeExternal(
            path, QStringLiteral("WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n WHERE x<9997) "
                                 "INSERT INTO ng_users(user_id,created_at) "
                                 "SELECT 'seed-'||x,'2024-01-01T00:00:00Z' FROM n")));
        QVERIFY((*peer)->insertRegexFilter(QStringLiteral("^old$")));
        FilterManager manager(**first);
        QVERIFY(manager.initialize());
        const auto own = manager.addNgUser(QStringLiteral("own"));
        QVERIFY(own && own->applied && !own->undoToken.isEmpty());
        QVERIFY(manager.engine().atCapacity());
        const auto before = manager.snapshot();
        QVERIFY((*peer)->removeNgUser(QStringLiteral("seed-0")).value_or(false));
        if (duplicate)
            QVERIFY((*peer)->addNgUser(QStringLiteral("new")).value_or(std::nullopt));

        // Reject a broken replacement before publishing or committing the insertion.
        QVERIFY(executeExternal(path, QStringLiteral("UPDATE regex_filters SET pattern='('")));
        const auto rejected = manager.addNgUser(QStringLiteral("new"));
        QVERIFY(!rejected && rejected.error().message.contains(QStringLiteral("invalid regex:")));
        QCOMPARE(manager.snapshot().ngUsers, before.ngUsers);
        QCOMPARE(manager.snapshot().regexFilters, before.regexFilters);
        const auto persisted = (*peer)->listNgUsers();
        QVERIFY(persisted);
        QCOMPARE(persisted->contains(QStringLiteral("new")), duplicate);
        QVERIFY(executeExternal(path, QStringLiteral("UPDATE regex_filters SET pattern='^remote$'")));

        ExternalDatabase writer(path);
        if (duplicate)
            QVERIFY(writer.exec(QStringLiteral("BEGIN IMMEDIATE")));
        const auto result = manager.addNgUser(QStringLiteral("new"));
        if (duplicate)
            QVERIFY(writer.exec(QStringLiteral("ROLLBACK")));
        QVERIFY2(result, result ? "" : qPrintable(result.error().message));
        QCOMPARE(result->applied, !duplicate);
        QCOMPARE(result->undoToken.isEmpty(), duplicate);
        const auto after = manager.snapshot();
        QCOMPARE(after.ngUsers.size() + after.regexFilters.size(), MaxFilterEntries);
        QVERIFY(!after.ngUsers.contains(QStringLiteral("seed-0")));
        QVERIFY(after.ngUsers.contains(QStringLiteral("new")));
        QCOMPARE(after.regexFilters.first().pattern, QStringLiteral("^remote$"));
        const auto undo = manager.undoLastNg(duplicate ? own->undoToken : result->undoToken);
        QVERIFY(undo && undo->restored);
        QCOMPARE(manager.engine().containsNgUser(QStringLiteral("own")), !duplicate);
        QCOMPARE(manager.engine().containsNgUser(QStringLiteral("new")), duplicate);
    }

    void regexAdditionReconcilesAFullStaleEngine_data() {
        QTest::addColumn<bool>("corruptSnapshot");
        QTest::newRow("valid snapshot") << false;
        QTest::newRow("invalid snapshot rolls back before retry") << true;
    }

    void regexAdditionReconcilesAFullStaleEngine() {
        QFETCH(bool, corruptSnapshot);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto firstStore = Store::openWithPath(path);
        auto secondStore = Store::openWithPath(path);
        QVERIFY(firstStore && secondStore);
        QVERIFY(executeExternal(
            path, QStringLiteral("WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n WHERE x<9996) "
                                 "INSERT INTO ng_users(user_id,created_at) "
                                 "SELECT 'seed-'||x,'2024-01-01T00:00:00Z' FROM n")));
        auto oldRegex = (*firstStore)->insertRegexFilter(QStringLiteral("^old$"));
        QVERIFY(oldRegex);
        FilterManager first(**firstStore), second(**secondStore);
        QVERIFY(first.initialize());
        QVERIFY(second.initialize());
        const auto ownNg = first.addNgUser(QStringLiteral("own"));
        QVERIFY(ownNg && ownNg->applied && !ownNg->undoToken.isEmpty());

        // The second duplicate refreshes the full engine. A third peer swap
        // leaves it full and stale again for the regex transaction below.
        for (int index = 0; index < 3; ++index) {
            const auto removed = second.removeNgUser(QStringLiteral("seed-%1").arg(index));
            QVERIFY(removed && removed->removed);
            const auto user = QStringLiteral("remote-%1").arg(index);
            const auto added = second.addNgUser(user);
            QVERIFY(added && added->applied);
            const auto duplicate = first.addNgUser(user);
            QVERIFY(duplicate && !duplicate->applied && duplicate->undoToken.isEmpty());
            const auto pending = first.snapshot();
            QCOMPARE(pending.ngUsers.size() + pending.regexFilters.size(),
                     index == 1 ? MaxFilterEntries - 1 : MaxFilterEntries);
        }
        const auto removedRegex = second.removeRegexFilter(oldRegex->filterId);
        QVERIFY(removedRegex && *removedRegex);
        const auto remoteRegex = second.addRegexFilter(QStringLiteral("^remote$"));
        QVERIFY(remoteRegex);
        const auto stale = first.snapshot();
        QCOMPARE(stale.ngUsers.size() + stale.regexFilters.size(), MaxFilterEntries);
        QVERIFY(first.engine().containsNgUser(QStringLiteral("seed-2")));
        const auto before = (*firstStore)->loadFilters();
        QVERIFY(before);
        QCOMPARE(before->ngUsers.size() + before->regexFilters.size(), MaxFilterEntries - 1);

        if (corruptSnapshot) {
            QVERIFY(executeExternal(path, QStringLiteral("UPDATE regex_filters SET pattern='('")));
            const auto invalid = first.addRegexFilter(QStringLiteral("^new$"));
            QVERIFY(!invalid);
            QVERIFY2(invalid.error().message.contains(QStringLiteral("invalid regex:")),
                     qPrintable(invalid.error().message));
            const auto persisted = (*firstStore)->listRegexFilters();
            QVERIFY(persisted);
            QCOMPARE(persisted->size(), 1);
            QCOMPARE(persisted->front().filterId, *remoteRegex);
            QCOMPARE(persisted->front().pattern, QStringLiteral("("));
            const auto active = first.snapshot();
            QCOMPARE(active.ngUsers, stale.ngUsers);
            QCOMPARE(active.regexFilters, stale.regexFilters);
            QVERIFY(executeExternal(path, QStringLiteral("UPDATE regex_filters SET pattern='^remote$'")));
        }

        const auto added = first.addRegexFilter(QStringLiteral("^new$"));
        QVERIFY2(added, added ? "" : qPrintable(added.error().message));
        const auto refreshed = first.snapshot();
        QCOMPARE(refreshed.ngUsers.size() + refreshed.regexFilters.size(), MaxFilterEntries);
        QVERIFY(!first.engine().containsNgUser(QStringLiteral("seed-0")));
        QVERIFY(!first.engine().containsNgUser(QStringLiteral("seed-1")));
        QVERIFY(first.engine().containsNgUser(QStringLiteral("remote-0")));
        QVERIFY(first.engine().containsNgUser(QStringLiteral("remote-1")));
        QVERIFY(!first.engine().containsNgUser(QStringLiteral("seed-2")));
        QVERIFY(first.engine().containsNgUser(QStringLiteral("remote-2")));
        QCOMPARE(refreshed.regexFilters.size(), 2);
        QCOMPARE(refreshed.regexFilters.front().filterId, *remoteRegex);
        QCOMPARE(refreshed.regexFilters.back().filterId, *added);
        QCOMPARE((*firstStore)->listRegexFilters().value(), refreshed.regexFilters);
        const auto overflow = first.addRegexFilter(QStringLiteral("^overflow$"));
        QVERIFY(!overflow);
        QVERIFY(overflow.error().message.contains(QStringLiteral("10000-entry safety limit")));
        QCOMPARE((*firstStore)->listRegexFilters().value(), refreshed.regexFilters);
        const auto undo = first.undoLastNg(ownNg->undoToken);
        QVERIFY(undo && undo->restored);
        QVERIFY(!first.engine().containsNgUser(QStringLiteral("own")));
        QVERIFY(!(*secondStore)->listNgUsers()->contains(QStringLiteral("own")));
    }

    void failedWritesDoNotChangeMemoryOrUndo() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto opened = Store::openWithPaths(path, directory.filePath(QStringLiteral("cache.db")));
        QVERIFY(opened);
        auto store = std::move(*opened);
        FilterManager manager(*store);
        QVERIFY(manager.initialize());
        const auto first = manager.addNgUser(QStringLiteral("kept"));
        QVERIFY(first);
        QVERIFY(executeExternal(path, QStringLiteral("CREATE TRIGGER reject_ng BEFORE INSERT ON ng_users BEGIN SELECT "
                                                     "RAISE(FAIL,'simulated write failure'); END")));
        auto failed = manager.addNgUser(QStringLiteral("failed"));
        QVERIFY(!failed);
        QVERIFY(failed.error().message.contains(QStringLiteral("save ng user")));
        QVERIFY(!manager.engine().containsNgUser(QStringLiteral("failed")));
        QVERIFY(manager.undoLastNg(first->undoToken)->restored);
    }

    void failuresOnDeletePreserveFilterAndUndo() {
        QTemporaryDir directory;
        const auto path = directory.filePath(QStringLiteral("data.db"));
        auto opened = Store::openWithPaths(path, directory.filePath(QStringLiteral("cache.db")));
        QVERIFY(opened);
        auto store = std::move(*opened);
        FilterManager manager(*store);
        QVERIFY(manager.initialize());
        const auto added = manager.addNgUser(QStringLiteral("u1"));
        QVERIFY(added);
        QVERIFY(executeExternal(path, QStringLiteral("CREATE TRIGGER reject_delete BEFORE DELETE ON ng_users BEGIN "
                                                     "SELECT RAISE(FAIL,'simulated delete failure'); END")));
        QVERIFY(!manager.removeNgUser(QStringLiteral("u1")));
        QVERIFY(!manager.undoLastNg(added->undoToken));
        QVERIFY(manager.engine().containsNgUser(QStringLiteral("u1")));
        QVERIFY(executeExternal(path, QStringLiteral("DROP TRIGGER reject_delete")));
        QVERIFY(manager.undoLastNg(added->undoToken)->restored);
    }

    void persistedFiltersReloadAndInvalidFiltersReportErrors() {
        QTemporaryDir directory;
        const auto path = directory.filePath(QStringLiteral("data.db"));
        const auto cache = directory.filePath(QStringLiteral("cache.db"));
        {
            auto opened = Store::openWithPaths(path, cache);
            QVERIFY(opened);
            FilterManager manager(**opened);
            QVERIFY(manager.initialize());
            QVERIFY(manager.addNgUser(QStringLiteral("persisted")));
            QVERIFY(manager.addRegexFilter(QStringLiteral("secret")));
        }
        {
            auto opened = Store::openWithPaths(path, cache);
            QVERIFY(opened);
            FilterManager manager(**opened);
            QVERIFY(manager.initialize());
            QCOMPARE(manager.snapshot().ngUsers.size(), 1);
            QCOMPARE(manager.snapshot().regexFilters.size(), 1);
            QVERIFY(!manager.undoLastNg(QStringLiteral("old-token"))->restored);
        }
        QVERIFY(executeExternal(path, QStringLiteral("UPDATE regex_filters SET pattern='('")));
        auto opened = Store::openWithPaths(path, cache);
        QVERIFY(opened);
        FilterManager manager(**opened);
        auto loaded = manager.initialize();
        QVERIFY(!loaded);
        QVERIFY(loaded.error().message.startsWith(QStringLiteral("invalid regex:")));
    }

    void oversizedMutationsAreRejected() {
        auto opened = Store::openMemory();
        QVERIFY(opened);
        FilterManager manager(**opened);
        QVERIFY(manager.initialize());
        QVERIFY(!manager.addNgUser(QString(MaxUserIdBytes + 1, QLatin1Char('u'))));
        QVERIFY(!manager.addRegexFilter(QString(MaxPatternBytes + 1, QLatin1Char('a'))));
        QVERIFY(manager.snapshot().ngUsers.isEmpty());
        QVERIFY(manager.snapshot().regexFilters.isEmpty());
    }

    void emptyStringsRetainOriginalMeaning() {
        auto opened = Store::openMemory();
        QVERIFY(opened);
        FilterManager manager(**opened);
        QVERIFY(manager.initialize());
        auto emptyUser = manager.addNgUser(QString());
        QVERIFY(emptyUser && emptyUser->applied);
        QVERIFY(manager.removeNgUser(QString())->removed);
        auto emptyPattern = manager.addRegexFilter(QString());
        QVERIFY(emptyPattern);
        QCOMPARE(manager.engine()
                     .shouldHide({QStringLiteral("c"), 0, QStringLiteral("u"), QStringLiteral("anything")})
                     .value_or(false),
                 true);
        QVERIFY((*opened)->listRegexFilters()->first().pattern.isEmpty());
    }
};

QTEST_GUILESS_MAIN(FilterManagerTest)
#include "filter_manager_test.moc"
