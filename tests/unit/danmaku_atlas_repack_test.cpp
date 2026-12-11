#include "../perf/bilinear_reference.hpp"
#include "danmaku/DanmakuAtlasPacker.hpp"
#include "danmaku/DanmakuAtlasPlacementPolicy.hpp"
#ifdef NICONEON_ATLAS_REASON_QA
#include "danmaku/DanmakuAtlasBackingDelta.hpp"
#include <QPainter>
#endif
#include "danmaku/DanmakuAtlasResidencyTrace.hpp"

#include <QPainter>
#include <QRegion>
#include <QSet>
#include <QTest>
#include <algorithm>
#include <array>

namespace {
void verifyPlacements(const DanmakuAtlasRepackPlan &plan, const QSize &pageSize) {
    const QRect page(QPoint(0, 0), pageSize);
    QSet<quint64> ids;
    for (qsizetype i = 0; i < plan.placements.size(); ++i) {
        const auto &placement = plan.placements[i];
        QVERIFY(page.contains(placement.rect));
        QVERIFY(!ids.contains(placement.spriteId));
        ids.insert(placement.spriteId);
        for (qsizetype j = 0; j < i; ++j)
            QVERIFY(!placement.rect.intersects(plan.placements[j].rect));
    }
}
} // namespace

class DanmakuAtlasRepackTest : public QObject {
    Q_OBJECT
  private slots:
    void placementSelectionPrioritizesSameKeyOnlyIfTheTickCannotFit() {
        using Policy = DanmakuAtlasPlacementPolicy;
        QCOMPARE(Policy::eligibleTick(9, 100, 99), quint64(9));
        QCOMPARE(Policy::eligibleTick(9, 100, 100), quint64(0));
        QCOMPARE(Policy::eligibleTick(9, 100, 101), quint64(0));
        const Policy::Sprite unique{1, false, {{11, {100, 60}}}};
        const Policy::Sprite shared{2, false, {{21, {100, 40}}}};
        const Policy::Sprite sameTextDifferentRasterKey{3, false, {{31, {100, 60}}}};

        Policy normal({100, 100}, 1, {});
        const auto fits = normal.placeTick({unique, shared, shared});
        QVERIFY(!fits.pressured);
        QCOMPARE(fits.accepted, (QVector<bool>{true, true, true}));
        QCOMPARE(normal.pages().first().placed.first().spriteId, quint64(11));

        Policy saturated({100, 100}, 1, {});
        const Policy::Sprite wideUnique{4, false, {{41, {100, 70}}}};
        const auto selection = saturated.placeTick({wideUnique, shared, sameTextDifferentRasterKey, shared});
        QVERIFY(selection.pressured);
        QCOMPARE(selection.accepted, (QVector<bool>{false, true, true, true}));
        QCOMPARE(selection.attemptOrder, (QVector<qsizetype>{1, 3, 0, 2}));
        QCOMPARE(selection.reusePriority, (QVector<bool>{false, true, false, true}));
        QCOMPARE(saturated.pages().first().placed.first().spriteId, quint64(21));
        QCOMPARE(saturated.pages().first().placed.size(), 2);

        Policy laterTick({100, 100}, 1, {});
        QVERIFY(laterTick.placeTick({sameTextDifferentRasterKey}).accepted.first());
        const auto later = laterTick.placeTick({shared, shared, unique});
        QCOMPARE(later.accepted, (QVector<bool>{true, true, false}));
        QCOMPARE(laterTick.pages().first().placed.first().spriteId, quint64(31));
    }

    void rejectedMultiTileSpriteLeavesNoPartialPlacementAndNeverDisplacesPinnedTile() {
        using Policy = DanmakuAtlasPlacementPolicy;
        const QSize pageSize(100, 100);
        DanmakuAtlasPacker packer(pageSize);
        const auto pinned = packer.insert({100, 50});
        const auto stale = packer.insert({100, 50});
        Policy policy(pageSize, 1, {{packer, {{10, pinned}}, quint64(stale.width() * stale.height()), false}});
        QVERIFY(!policy.place({1, false, {{11, {100, 30}}, {12, {100, 25}}}}));
        QCOMPARE(policy.pages().first().placed.size(), 1);
        QVERIFY(!policy.pages().first().rebuild);
        const auto result = policy.placeTick({{2, false, {{21, {100, 50}}}}, {3, false, {{31, {100, 10}}}}});
        QCOMPARE(result.accepted, (QVector<bool>{true, false}));
        QVERIFY(policy.pages().first().rebuild);
        QCOMPARE(policy.pages().first().placed.at(0).spriteId, quint64(10));
        QCOMPARE(policy.pages().first().placed.at(0).rect, pinned);
        QCOMPARE(policy.pages().first().placed.at(1).spriteId, quint64(21));
    }

#ifdef NICONEON_ATLAS_REASON_QA
    void writtenAtlasFootprintRetainsOrphanPixelsThroughRebuild() {
        const QRect bounds(0, 0, 120, 80);
        const QRect retained(0, 0, 25, 25);
        const QRect retired(30, 5, 80, 40);
        const QRect replacement(30, 5, 40, 40);
        QImage image(bounds.size(), QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::transparent);
        {
            QPainter paint(&image);
            paint.fillRect(retained, Qt::blue);
            paint.fillRect(retired, Qt::red);
        }
        std::optional<QRegion> known = QRegion{};
        danmakuMarkAtlasWrite(known, retained);
        danmakuMarkAtlasWrite(known, retired);
        QVERIFY(known);
        const auto current = danmakuAtlasOccupiedRegion(bounds, {{1, retained}, {3, replacement}});
        QVERIFY(current);
        const auto clears = danmakuAtlasSubtractRegion(*known, *current);
        QVERIFY(clears);
        QCOMPARE(danmakuClearAtlasHoles(image, *clears), quint64(40 * 40 * 4));
        {
            QPainter paint(&image);
            paint.setCompositionMode(QPainter::CompositionMode_Source);
            paint.fillRect(replacement, Qt::transparent);
            paint.fillRect(QRect(31, 6, 5, 5), QColor(0, 200, 0, 128));
        }
        QImage expected(bounds.size(), image.format());
        expected.fill(Qt::transparent);
        {
            QPainter paint(&expected);
            paint.fillRect(retained, Qt::blue);
            paint.fillRect(QRect(31, 6, 5, 5), QColor(0, 200, 0, 128));
        }
        QCOMPARE(image, expected);

        for (int y = 0; y < 33; ++y)
            for (int x = 0; x < 33; ++x)
                danmakuMarkAtlasWrite(known, QRect(150 + 2 * x, 150 + 2 * y, 1, 1));
        QVERIFY(!known);
        danmakuMarkAtlasWrite(known, retained);
        QVERIFY(!known);
        const auto fullComplement = danmakuAtlasRebuildHoles(bounds, {{1, retained}, {3, replacement}});
        QVERIFY(fullComplement);
        danmakuClearAtlasHoles(image, *fullComplement);
        known = current;
        QCOMPARE(*known, QRegion(retained).united(replacement));
        QCOMPARE(image, expected);
    }

    void sourceRowCopyMatchesPainterWithPaddedAndUnalignedCrops() {
        const auto format = QImage::Format_RGBA8888_Premultiplied;
        alignas(4) std::array<uchar, 80> sourcePixels{};
        alignas(4) std::array<uchar, 144> targetPixels{};
        QImage source(sourcePixels.data(), 4, 4, 20, format);
        QImage target(targetPixels.data(), 5, 6, 24, format);
        target.fill(QColor(215, 145, 29));
        source.fill(Qt::transparent);
        source.setPixelColor(1, 1, QColor(25, 65, 210, 127));
        source.setPixelColor(2, 2, QColor(20, 230, 47));
        auto expected = target.copy();
        const QRect from(1, 1, 2, 2);
        const QRect to(3, 3, 2, 2);
        {
            QPainter painter(&expected);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(to, source, from);
        }
        QVERIFY(danmakuCopyAtlasTileRows(target, to, source, from));
        QCOMPARE(target, expected);
        QCOMPARE(target.pixelColor(4, 3), QColor(Qt::transparent));
        QCOMPARE(target.pixelColor(2, 3), QColor(215, 145, 29));

        source.setColorSpace(QColorSpace(QColorSpace::SRgb));
        QVERIFY(!danmakuCopyAtlasTileRows(target, to, source, from));
        source.setColorSpace({});
        source.setDevicePixelRatio(2.0);
        QVERIFY(!danmakuCopyAtlasTileRows(target, to, source, from));
        source.setDevicePixelRatio(1.0);
        QVERIFY(!danmakuCopyAtlasTileRows(target, to, source, from.adjusted(1, 0, 0, 0)));
        QVERIFY(!danmakuCopyAtlasTileRows(target, to.translated(1, 0), source, from));
        QCOMPARE(target, expected);

        alignas(4) std::array<uchar, 40> overlapping{};
        const QImage first(overlapping.data(), 2, 2, 12, format);
        QImage second(overlapping.data() + 4, 2, 2, 12, format);
        QVERIFY(!danmakuCopyAtlasTileRows(second, second.rect(), first, first.rect()));
    }

    void terminalRejectionDistinguishesAreaGeometryRecoveryAndOversize() {
        using Policy = DanmakuAtlasPlacementPolicy;
        using Reason = Policy::RejectReason;
        const QSize pageSize(100, 100);
        DanmakuAtlasPacker shelf(pageSize);
        const QRect pinned = shelf.insert({60, 100});
        Policy geometry(pageSize, 1, {{shelf, {{10, pinned}}, 0, false}});
        const auto shape = Policy::Sprite{4, false, {{41, {100, 40}}}};
        const auto withoutTrace = geometry.placeTick({shape});
        QVERIFY(withoutTrace.rejections.isEmpty());
        geometry.enableRejectionDiagnostics();
        const auto exactArea = geometry.placeTick({shape});
        QCOMPARE(exactArea.accepted, withoutTrace.accepted);
        QCOMPARE(exactArea.attemptOrder, withoutTrace.attemptOrder);
        QCOMPARE(exactArea.rejections.size(), 1);
        const auto outsideShelf = exactArea.rejections.value(0);
        QCOMPARE(outsideShelf.reason, Reason::ShelfGeometry);
        QCOMPARE(outsideShelf.protectedPixels + outsideShelf.additionalPixels, outsideShelf.budgetPixels);
        QCOMPARE(outsideShelf.testedRecoveryPages, 0);

        const auto multi = geometry.placeTick({{5, false, {{51, {40, 60}}, {52, {40, 50}}}}});
        const auto area = multi.rejections.value(0);
        QCOMPARE(area.reason, Reason::AreaLimit);
        QCOMPARE(area.protectedPixels, quint64(6000));
        QCOMPARE(area.additionalPixels, quint64(4400));
        QCOMPARE(area.firstFailedTile, QSize(40, 50));
        QCOMPARE(geometry.pages().first().placed.size(), 1);
        QCOMPARE(geometry.pages().first().placed.first().rect, pinned);

        const auto oversize = geometry.placeTick({{6, false, {{61, {101, 70}}}}}).rejections.value(0);
        QCOMPARE(oversize.reason, Reason::OversizeTile);
        QVERIFY(oversize.protectedPixels + oversize.additionalPixels > oversize.budgetPixels);
        const auto invalid = geometry.placeTick({{7, false, {{71, {0, 1}}}}}).rejections.value(0);
        QCOMPARE(invalid.reason, Reason::InvalidTiles);

        const auto inactive = shelf.insert({40, 100});
        QVERIFY(inactive.isValid());
        Policy recovery(pageSize, 1, {{shelf, {{10, pinned}}, 4000, false}});
        recovery.enableRejectionDiagnostics();
        const auto exhausted = recovery.placeTick({shape}).rejections.value(0);
        QCOMPARE(exhausted.reason, Reason::RecoveryExhausted);
        QCOMPARE(exhausted.protectedPixels, quint64(6000));
        QCOMPARE(exhausted.testedRecoveryPages, 1);
    }

    void reasonEvidenceFollowsActualAttemptOrderAndSharedTileIdentity() {
        using Policy = DanmakuAtlasPlacementPolicy;
        Policy policy({100, 100}, 1, {});
        policy.enableRejectionDiagnostics();
        const Policy::Sprite first{1, false, {{11, {100, 70}}}};
        const Policy::Sprite shared{2, false, {{21, {100, 40}}}};
        const auto trial = policy.placeTick({first, shared, shared});
        QCOMPARE(trial.attemptOrder, (QVector<qsizetype>{1, 2, 0}));
        QCOMPARE(trial.accepted, (QVector<bool>{false, true, true}));
        QCOMPARE(trial.rejections.size(), 1);
        QCOMPARE(trial.rejections.value(0).protectedPixels, quint64(4000));
        QCOMPARE(trial.rejections.value(0).additionalPixels, quint64(7000));
        QCOMPARE(policy.pages().first().placed.size(), 1);
    }

    void freeRectanglesFillAShelfHoleAndPreserveEveryPinnedCoordinate() {
        using Policy = DanmakuAtlasPlacementPolicy;
        const QSize size(100, 100);
        DanmakuAtlasPacker shelves(size);
        const auto tall = shelves.insert({40, 70});
        const auto shortTile = shelves.insert({60, 20});
        const QVector<Policy::Page> pinned{{shelves, {{10, tall}, {20, shortTile}}, 0, false}};
        const Policy::Sprite fitsHole{3, false, {{31, {60, 80}}}};
        Policy baseline(size, 1, pinned);
        QVERIFY(!baseline.place(fitsHole));

        Policy candidate(size, 1, pinned);
        candidate.enableRejectionDiagnostics();
        candidate.enableFreeRectanglePlacement();
        const auto aborted = candidate.placeTick({{4, false, {{41, {60, 80}}, {42, {100, 21}}}}});
        QVERIFY(!aborted.accepted.first());
        QCOMPARE(candidate.pages().first().placed.size(), 2);
        QCOMPARE(candidate.pages().first().placed.at(0).rect, tall);
        QCOMPARE(candidate.pages().first().placed.at(1).rect, shortTile);
        QVERIFY(candidate.place(fitsHole));
        const QRect hole(40, 20, 60, 80);
        QCOMPARE(candidate.pages().first().placed.at(2).rect, hole);
        QVERIFY(!candidate.place({5, false, {{51, {60, 80}}}}));

        // On a new sync the solver derives geometry from persisted physical
        // rectangles, including the newly occupied hole.
        Policy nextSync(size, 1, candidate.pages());
        nextSync.enableFreeRectanglePlacement();
        QVERIFY(!nextSync.place({6, false, {{61, {60, 80}}}}));
        QCOMPARE(nextSync.pages().first().placed.at(2).rect, hole);
    }

    void boundedFreeSearchLeavesPinnedTilesAndReportsItsOwnLimit() {
        using Policy = DanmakuAtlasPlacementPolicy;
        using Reason = Policy::RejectReason;
        const QSize size(100, 100);
        DanmakuAtlasPacker shelves(size);
        const auto pinnedTile = shelves.insert({30, 30});
        Policy trial(size, 1, {{shelves, {{10, pinnedTile}}, 0, false}});
        trial.enableRejectionDiagnostics();
        trial.enableFreeRectanglePlacement(1);
        const auto result = trial.placeTick({{2, false, {{21, {40, 40}}}}});
        QVERIFY(!result.accepted.first());
        QCOMPARE(result.rejections.value(0).reason, Reason::WorkLimit);
        QCOMPARE(trial.freeRectangleMeter().tests, 1);
        QCOMPARE(trial.pages().first().placed.size(), 1);
        QCOMPARE(trial.pages().first().placed.first().rect, pinnedTile);
    }

    void overlappingFreeRectanglesAreAllCutWhenPlacing() {
        DanmakuAtlasFreeRects spaces;
        spaces.reset({100, 100});
        DanmakuAtlasFreeRects::Meter meter;
        const QRect center(40, 40, 20, 20);
        const QRect corner(0, 0, 40, 40);
        QCOMPARE(spaces.occupy(center, meter), DanmakuAtlasFreeRects::Limit::None);
        QCOMPARE(spaces.rectangles().size(), 4);
        QCOMPARE(spaces.occupy(corner, meter), DanmakuAtlasFreeRects::Limit::None);
        for (const auto &free : spaces.rectangles()) {
            QVERIFY(!free.intersects(center));
            QVERIFY(!free.intersects(corner));
        }
    }

    void speculativeFreeSearchLeavesBudgetForSameRasterPriority() {
        using Policy = DanmakuAtlasPlacementPolicy;
        Policy policy({100, 100}, 1, {});
        policy.enableRejectionDiagnostics();
        policy.enableFreeRectanglePlacement(3);
        const Policy::Sprite first{1, false, {{11, {100, 70}}}};
        const Policy::Sprite shared{2, false, {{21, {100, 40}}}};
        const auto trial = policy.placeTick({first, shared, shared});
        QCOMPARE(trial.attemptOrder, (QVector<qsizetype>{1, 2, 0}));
        QCOMPARE(trial.accepted, (QVector<bool>{false, true, true}));
        QCOMPARE(policy.pages().first().placed.first().spriteId, quint64(21));
        QVERIFY(policy.freeRectangleMeter().tests <= 3);
    }

    void deltaBackingMatchesEveryReferenceTexelIncludingRetiredOrphans() {
        const QRect page(0, 0, 64, 48);
        const QRect preserved(0, 0, 13, 16), first(15, 0, 11, 16), second(27, 0, 11, 16);
        const QVector<DanmakuAtlasPlacement> plan{{1, preserved}, {2, second}, {3, first}};
        auto translucent = [](QSize size, QColor color) {
            QImage image(size, QImage::Format_RGBA8888_Premultiplied);
            image.fill(color);
            // Assembled margins include an exactly transparent texel.
            image.setPixelColor(0, 0, Qt::transparent);
            return image;
        };
        const auto keepPixels = translucent(preserved.size(), QColor(0, 128, 80, 117));
        const auto firstPixels = translucent(first.size(), QColor(155, 220, 0, 135));
        const auto secondPixels = translucent(second.size(), Qt::transparent);

        QImage delta(page.size(), QImage::Format_RGBA8888_Premultiplied);
        delta.fill(Qt::red); // evicted areas are no longer in the resident map.
        {
            QPainter painter(&delta);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(preserved, keepPixels);
            painter.drawImage(first, firstPixels);
            painter.drawImage(second, secondPixels);
        }
        const auto holes = danmakuAtlasRebuildHoles(page, plan);
        QVERIFY(holes.has_value());
        const auto occupied =
            preserved.width() * preserved.height() + first.width() * first.height() + second.width() * second.height();
        QCOMPARE(danmakuClearAtlasHoles(delta, *holes), quint64(4 * (page.width() * page.height() - occupied)));
        {
            QPainter painter(&delta);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(second, firstPixels);
            painter.drawImage(first, secondPixels);
        }
        QImage full(page.size(), QImage::Format_RGBA8888_Premultiplied);
        full.fill(Qt::transparent);
        {
            QPainter painter(&full);
            painter.drawImage(preserved, keepPixels);
            painter.drawImage(second, firstPixels);
            painter.drawImage(first, secondPixels);
        }
        QCOMPARE(delta, full);
        QVERIFY(!danmakuAtlasRebuildHoles(page, {{1, preserved}, {2, preserved.translated(1, 0)}}));
        QVERIFY(!danmakuAtlasRebuildHoles(page, {{1, QRect(60, 40, 10, 10)}}));
    }
#endif

    void jointOrderRescuesShapeIncompatibleProtectedFirstShelves() {
        const QSize page(100, 100);
        const QVector<DanmakuAtlasRepackCandidate> active{{1, {70, 30}}, {2, {80, 25}}};
        const QVector<DanmakuAtlasRepackCandidate> pending{{3, {20, 60}}};
        QVERIFY(!planDanmakuAtlasRepack(page, active, pending).canCommit);
        const auto alternative = planDanmakuAtlasJointRepack(page, active, pending);
        QVERIFY(alternative.canCommit);
        QCOMPARE(alternative.admittedSprites, 1);
        QCOMPARE(alternative.placements.size(), 3);
        verifyPlacements(alternative, page);
        for (const auto &piece : alternative.placements) {
            const QSize original = piece.spriteId == 3 ? pending.front().size : active.at(piece.spriteId - 1).size;
            QCOMPARE(piece.rect.size(), original);
        }
        QVERIFY(!planDanmakuAtlasJointRepack(page, {{1, {100, 70}}}, {{2, {100, 40}}, {3, {100, 35}}}).canCommit);
    }
    void traceSeparatesInitialWaitRecoveryReappearanceAndExit() {
        using Trace = DanmakuAtlasResidencyTrace;
        using Observation = Trace::Observation;
        const auto drawing = QStringLiteral("drawn");
        const auto hidden = QStringLiteral("hidden");
        const auto waiting = QStringLiteral("waiting");
        Trace trace;
        QCOMPARE(trace.beginPass(), 1u);
        trace.observe(drawing, Observation::Unresident, false, 10);
        trace.observe(hidden, Observation::Unresident, false, 10);
        trace.observe(waiting, Observation::Unresident, false, 10);
        QCOMPARE(trace.beginPass(), 2u); // May be another draw of the same snapshot.
        trace.observe(drawing, Observation::Unresident, false, 20);
        trace.observe(waiting, Observation::PlacedWithoutDraw, false, 20);
        QCOMPARE(trace.beginPass(), 3u);
        trace.observe(drawing, Observation::Submitted, false, 35);
        QCOMPARE(trace.beginPass(), 4u);
        trace.observe(drawing, Observation::Unresident, true, 40);
        trace.observe(hidden, Observation::Unresident, false, 40);
        QCOMPARE(trace.beginPass(), 5u);
        trace.observe(drawing, Observation::Submitted, true, 60);
        trace.observe(hidden, Observation::Unresident, false, 60);
        const auto fallback = QStringLiteral("fallback");
        trace.observe(fallback, Observation::UnresidentWithFallbackDraw, false, 60);
        const auto result = trace.finish();
        const auto received = result.comments.value(drawing);
        QCOMPARE(received.framesBeforeFirstDraw, 2);
        QCOMPARE(received.framesAfterFirstDraw, 1);
        QCOMPARE(received.episodesBeforeFirstDraw, 1);
        QCOMPARE(received.episodesAfterFirstDraw, 1);
        QCOMPARE(received.drewOnNextObservation, 2);
        QCOMPARE(received.maxUnresidentSpanNs, 10);
        const auto disappeared = result.comments.value(hidden);
        QCOMPARE(disappeared.episodesBeforeFirstDraw, 2);
        QCOMPARE(disappeared.leftActive, 1);
        QVERIFY(disappeared.episodeOpen);
        QCOMPARE(disappeared.drewOnNextObservation, 0);
        QCOMPARE(result.comments.value(waiting).otherWaitOnNextObservation, 1);
        const auto drawnWithFallback = result.comments.value(fallback);
        QCOMPARE(drawnWithFallback.framesBeforeFirstDraw, 1);
        QCOMPARE(drawnWithFallback.drewThroughFallback, 1);
        QVERIFY(drawnWithFallback.submittedByTraceEnd);
        QVERIFY(!drawnWithFallback.episodeOpen);
        QCOMPARE(trace.beginPass(), 0u);
    }
    void tracePressurePeakAndOverflowRemainExplicit() {
        using Trace = DanmakuAtlasResidencyTrace;
        Trace trace(1);
        QCOMPARE(trace.beginPass(), 1u);
        trace.observe(QStringLiteral("first"), Trace::Observation::Unresident, false, 10);
        trace.observe(QStringLiteral("duplicate"), Trace::Observation::Unresident, false, 10);
        trace.observe(QStringLiteral("first"), Trace::Observation::Unresident, false, 10);
        auto *peak = trace.replacePeakPressure(5, 2, 1);
        QVERIFY(peak);
        peak->activeTiles.push_back({1, QSize(11, 12), -1, {}});
        QVERIFY(!trace.replacePeakPressure(6, 2, 1)); // Never replaces a peak on another observation of a tie.
        QVERIFY(!trace.replacePeakPressure(7, 3, Trace::PressureTileCapacity + 1));
        const auto result = trace.finish();
        QCOMPARE(result.droppedObservations, 3u);
        QCOMPARE(result.peakPressure.snapshotSequence, 7u);
        QCOMPARE(result.peakPressure.unplacedTiles, 3);
        QVERIFY(result.peakPressure.activeTiles.isEmpty());
        QCOMPARE(result.comments.size(), 1);
    }
    void bilinearReferenceUsesPhysicalPixelCenters() {
        for (const qreal dpr : {1.0, 1.5, 2.0}) {
            QImage source(4, 4, QImage::Format_RGBA8888_Premultiplied);
            source.setDevicePixelRatio(dpr);
            source.fill(Qt::transparent);
            source.setPixelColor(1, 1, QColor(255, 0, 0, 128));
            QImage target(8, 8, QImage::Format_RGBA8888_Premultiplied);
            target.setDevicePixelRatio(dpr);
            target.fill(QColor(96, 96, 96));
            niconeon::perf::drawBilinearReference(target, source, {1.25 / dpr, 1.0 / dpr});
            QCOMPARE(target.pixelColor(2, 2), QColor(156, 60, 60));
            QCOMPARE(target.pixelColor(3, 2), QColor(116, 84, 84));
            QCOMPARE(target.pixelColor(0, 0), QColor(96, 96, 96));
            target.fill(QColor(96, 96, 96));
            niconeon::perf::drawBilinearReference(target, source, {-0.25 / dpr, 0});
            QCOMPARE(target.pixelColor(0, 1), QColor(116, 84, 84));
        }
    }
    void bilinearReferenceUsesDeclaredLogicalSizeAfterCeil() {
        QImage source(5, 3, QImage::Format_RGBA8888_Premultiplied);
        source.setDevicePixelRatio(1.5); // logical3x2 rasterizes to ceil(4.5)x3.
        source.fill(Qt::transparent);
        source.setPixelColor(2, 1, QColor(255, 0, 0, 255));
        QImage correct(12, 8, QImage::Format_RGBA8888_Premultiplied);
        correct.setDevicePixelRatio(1.5);
        correct.fill(Qt::black);
        auto nominalDprOnly = correct;
        niconeon::perf::drawBilinearReference(correct, source, {0, 0}, 1, QSizeF(3, 2));
        niconeon::perf::drawBilinearReference(nominalDprOnly, source, {0, 0});
        // Physical pixel center2.5 maps to source center(2.5/1.5)*(5/3)-0.5=2.2777...
        QCOMPARE(correct.pixelColor(2, 1).red(), 184);
        QCOMPARE(nominalDprOnly.pixelColor(2, 1).red(), 255);
    }
    void bilinearReferenceRejectsSnappingAndDisplacement_data() {
        QTest::addColumn<QString>("family");
        QTest::addColumn<qreal>("dpr");
        QTest::addColumn<qreal>("offset");
        for (const auto &family :
             {QStringLiteral("DejaVu Sans"), QStringLiteral("DejaVu Serif"), QStringLiteral("Noto Sans CJK JP")})
            for (const qreal dpr : {1.0, 1.5, 2.0})
                for (const qreal offset : {-0.5, -0.25, 0.25, 0.5})
                    QTest::newRow(qPrintable(QStringLiteral("%1-%2-%3").arg(family).arg(dpr).arg(offset)))
                        << family << dpr << offset;
    }
    void bilinearReferenceRejectsSnappingAndDisplacement() {
        QFETCH(QString, family);
        QFETCH(qreal, dpr);
        QFETCH(qreal, offset);
        QImage source(QSize(320 * dpr, 48 * dpr), QImage::Format_RGBA8888_Premultiplied);
        source.setDevicePixelRatio(dpr);
        source.fill(Qt::transparent);
        {
            QPainter paint(&source);
            QFont font(family);
            font.setPixelSize(24);
            paint.setFont(font);
            paint.setPen(Qt::white);
            paint.drawText(QRectF(0, 0, 320, 48), Qt::AlignCenter, QStringLiteral("WHITE é 日本語 123"));
        }
        QImage background(QSize(350 * dpr, 70 * dpr), QImage::Format_RGBA8888_Premultiplied);
        background.setDevicePixelRatio(dpr);
        background.fill(QColor(96, 96, 96));
        const auto differingPixels = [](const QImage &a, const QImage &b, int tolerance) {
            int count = 0;
            for (int y = 0; y < a.height(); ++y)
                for (int x = 0; x < a.width(); ++x) {
                    const auto *pa = a.constScanLine(y) + x * 4;
                    const auto *pb = b.constScanLine(y) + x * 4;
                    for (int c = 0; c < 4; ++c)
                        if (std::abs(int(pa[c]) - int(pb[c])) > tolerance) {
                            ++count;
                            break;
                        }
                }
            return count;
        };
        QImage integerPainter = background, integerOracle = background;
        {
            QPainter paint(&integerPainter);
            paint.drawImage(QPointF(12 / dpr, 8 / dpr), source);
        }
        niconeon::perf::drawBilinearReference(integerOracle, source, {12 / dpr, 8 / dpr});
        QCOMPARE(differingPixels(integerPainter, integerOracle, 1), 0);
        QImage linear = background, snapped = background, displaced = background;
        const QPointF position((12 + offset) / dpr, 8 / dpr);
        niconeon::perf::drawBilinearReference(linear, source, position);
        {
            QPainter paint(&snapped);
            paint.setRenderHint(QPainter::SmoothPixmapTransform);
            paint.drawImage(position, source); // Known nearest/snap negative control.
        }
        niconeon::perf::drawBilinearReference(displaced, source, position + QPointF(1 / dpr, 0));
        QVERIFY(differingPixels(linear, snapped, 8) > 50);
        QVERIFY(differingPixels(linear, displaced, 8) > 50);
    }
    void batchesAllFittingPendingSprites() {
        const auto plan =
            planDanmakuAtlasRepack({100, 100}, {{1, {100, 30}}}, {{2, {50, 30}}, {3, {50, 30}}, {4, {100, 40}}});
        QVERIFY(plan.canCommit);
        QCOMPARE(plan.admittedSprites, 3);
        QCOMPARE(plan.placements.size(), 4);
        QCOMPARE(plan.placements.first().spriteId, 1u);
        verifyPlacements(plan, {100, 100});
    }

    void protectsEveryActiveSpriteWhenOnlyPartOfTheBatchFits() {
        const auto plan = planDanmakuAtlasRepack({100, 100}, {{1, {100, 60}}},
                                                 {{2, {100, 50}}, {3, {50, 40}}, {4, {50, 40}}, {5, {1, 1}}});
        QVERIFY(plan.canCommit);
        QCOMPARE(plan.admittedSprites, 2);
        QCOMPARE(plan.placements.size(), 3);
        QCOMPARE(plan.placements[0].spriteId, 1u);
        QCOMPARE(plan.placements[1].spriteId, 3u);
        QCOMPARE(plan.placements[2].spriteId, 4u);
        verifyPlacements(plan, {100, 100});
    }

    void failureDoesNotMutateExistingPackingState() {
        DanmakuAtlasPacker original({100, 100});
        QCOMPARE(original.insert({80, 60}), QRect(0, 0, 80, 60));
        const auto impossibleActive = planDanmakuAtlasRepack({100, 100}, {{1, {80, 60}}, {2, {80, 60}}}, {{3, {1, 1}}});
        QVERIFY(!impossibleActive.canCommit);
        const auto noNewSprite = planDanmakuAtlasRepack({100, 100}, {{1, {80, 60}}}, {{3, {101, 1}}});
        QVERIFY(!noNewSprite.canCommit);
        QCOMPARE(original.insert({20, 60}), QRect(80, 0, 20, 60));
        QCOMPARE(original.insert({100, 40}), QRect(0, 60, 100, 40));
    }

    void deduplicatesPendingAndSkipsInvalidSizes() {
        const auto plan = planDanmakuAtlasRepack(
            {100, 100}, {{1, {50, 50}}},
            {{1, {50, 50}}, {2, {50, 50}}, {2, {50, 50}}, {3, {101, 1}}, {4, {1, 101}}, {5, {0, 1}}, {0, {1, 1}}});
        QVERIFY(plan.canCommit);
        QCOMPARE(plan.admittedSprites, 1);
        QCOMPARE(plan.placements.size(), 2);
        verifyPlacements(plan, {100, 100});
    }

    void packingIsDeterministicAcrossResidentHashOrder() {
        QVector<DanmakuAtlasRepackCandidate> active{{1, {30, 40}}, {2, {50, 30}}, {3, {20, 20}}};
        QVector<DanmakuAtlasRepackCandidate> pending{{4, {10, 10}}, {5, {20, 10}}, {6, {10, 10}}};
        const auto first = planDanmakuAtlasRepack({100, 100}, active, pending);
        std::reverse(active.begin(), active.end());
        std::reverse(pending.begin(), pending.end());
        const auto second = planDanmakuAtlasRepack({100, 100}, active, pending);
        QVERIFY(first.canCommit);
        QVERIFY(second.canCommit);
        QCOMPARE(first.admittedSprites, second.admittedSprites);
        QCOMPARE(first.placements.size(), second.placements.size());
        for (qsizetype i = 0; i < first.placements.size(); ++i) {
            QCOMPARE(first.placements[i].spriteId, second.placements[i].spriteId);
            QCOMPARE(first.placements[i].rect, second.placements[i].rect);
        }
        verifyPlacements(first, {100, 100});
    }

    void fullWidthIdsDoNotAliasPieces() {
        const quint64 a = quint64(1) << 32, b = quint64(2) << 32;
        const auto plan = planDanmakuAtlasRepack({100, 100}, {{a, {25, 25}}}, {{a + 1, {25, 25}}, {b, {25, 25}}});
        QVERIFY(plan.canCommit);
        QCOMPARE(plan.admittedSprites, 2);
        verifyPlacements(plan, {100, 100});
    }
    void croppedTilesRetainEveryPixelAndGutter() {
        QImage image(4714, 84, QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::transparent);
        for (int y = 13; y < 70; ++y)
            for (int x = 7; x < 4704; ++x)
                image.setPixelColor(x, y, QColor((x * 7) % 255, (y * 3) % 255, (x + y) % 255, 1 + (x + y) % 255));
        const auto regions = danmakuAtlasTiles(image);
        QCOMPARE(regions.size(), 3);
        QImage restored(image.size(), image.format());
        restored.fill(Qt::transparent);
        QRegion covered;
        QPainter painter(&restored);
        for (const auto &region : regions) {
            QVERIFY(region.source.width() <= 2048 && region.source.height() <= 2048);
            QVERIFY(image.rect().contains(region.source));
            QVERIFY(region.source.contains(region.core));
            QVERIFY(covered.intersected(region.core).isEmpty());
            covered += region.core;
            // Reconstruct through exactly the same source/core offset used by UVs.
            const auto uploaded = image.copy(region.source);
            painter.drawImage(region.core, uploaded,
                              QRect(region.core.topLeft() - region.source.topLeft(), region.core.size()));
            if (region.core.left() > 0)
                QCOMPARE(region.source.left(), region.core.left() - 1);
            if (region.core.right() < image.width() - 1)
                QCOMPARE(region.source.right(), region.core.right() + 1);
        }
        painter.end();
        QCOMPARE(restored, image);
        QVERIFY(covered.contains(QRect(7, 13, 4697, 57)));
    }
    void transparentAndEdgeImagesStayValid() {
        QImage blank(80, 42, QImage::Format_RGBA8888_Premultiplied);
        blank.fill(Qt::transparent);
        const auto empty = danmakuAtlasTiles(blank);
        QCOMPARE(empty.size(), 1);
        QCOMPARE(empty.first().core, QRect(0, 0, 1, 1));
        QImage edge(4097, 42, QImage::Format_RGBA8888_Premultiplied);
        edge.fill(QColor(255, 255, 255, 1));
        const auto regions = danmakuAtlasTiles(edge);
        QCOMPARE(regions.size(), 3);
        QRegion covered;
        for (const auto &r : regions)
            covered += r.core;
        QCOMPARE(covered, QRegion(edge.rect()));
        QVERIFY(danmakuAtlasTiles({}, 2048).isEmpty());
        QVERIFY(danmakuAtlasTiles(edge, 2).isEmpty());
    }
    void fractionalMappingPreservesWholeSpriteGeometry() {
        const QSize physical(503, 63), logical(335, 42);
        const QPointF origin(10.25, 20.5);
        const auto whole = danmakuAtlasTileLogicalRect(QRect(QPoint(0, 0), physical), physical, logical, origin);
        QCOMPARE(whole, QRectF(origin, QSizeF(logical)));
        const auto left = danmakuAtlasTileLogicalRect({0, 0, 250, 63}, physical, logical, origin);
        const auto right = danmakuAtlasTileLogicalRect({250, 0, 253, 63}, physical, logical, origin);
        QVERIFY(qAbs(left.right() - right.left()) < 1e-10);
        QVERIFY(qAbs(right.right() - whole.right()) < 1e-10);
    }

    void retainedPackStateAcceptsFutureSpritesWithoutAnotherRepack() {
        auto plan = planDanmakuAtlasRepack({100, 100}, {{1, {100, 40}}}, {{2, {100, 20}}});
        QVERIFY(plan.canCommit);
        QCOMPARE(plan.packer.insert({100, 40}), QRect(0, 60, 100, 40));
        QVERIFY(!plan.packer.insert({1, 1}).isValid());
    }
};

QTEST_MAIN(DanmakuAtlasRepackTest)
#include "danmaku_atlas_repack_test.moc"
