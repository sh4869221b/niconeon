#include "comments/CommentTimeline.hpp"
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "playback/GraphicsEnvironment.hpp"
#include "playback/MpvItem.hpp"
#include "startup_qa_trace.hpp"
#ifdef ARM_CANDIDATE
#define main niconeonExistingCpuReplay
#include "startup_raster_proof.cpp"
#undef main
#endif

#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTimer>
#include <QVariantMap>
#include <memory>

namespace {
using niconeon::CommentList;
constexpr auto mediaHash = "6515210c9021160ae19f65e3237d092bee684a9a9247b68f55a5a61965227af4";

CommentList makeEvents(const QString &name) {
    CommentList result;
    if (name == QStringLiteral("none"))
        return result;
    auto add = [&](qint64 time, int count) {
        for (int i = 0; i < count; ++i) {
            const auto id = QString::number(result.size());
            result.append({id, time, QStringLiteral("fixture"), QStringLiteral("開始 %1 WELCOME العربية é").arg(id)});
        }
    };
    add(0, 24);
    if (name == QStringLiteral("dense"))
        for (int at = 80; at <= 2000; at += 80)
            add(at, 6);
    return result;
}

QByteArray fileDigest(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    return hash.result().toHex();
}
} // namespace

int main(int argc, char **argv) {
    // The runner establishes the private environment before any Qt setup.
    if (qEnvironmentVariable("NICONEON_STARTUP_PLAYBACK_QA") != QStringLiteral("isolated-v1") ||
        qEnvironmentVariable("QT_DISABLE_SHADER_DISK_CACHE") != QStringLiteral("1") ||
        qEnvironmentVariable("QML_DISK_CACHE") != QStringLiteral("aot"))
        return 64;
    niconeon::configureGraphicsEnvironment();
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"clip", "Absolute path to the pinned synthetic AAC/video fixture", "path"});
    parser.addOption({"case", "Fixture case: none, zero or dense", "name"});
    parser.addOption({"strategy", "ordinary or prepare (candidate only)", "name", "ordinary"});
    parser.addOption({"output", "Private JSON output", "path"});
    parser.addOption({"smoke", "Use an explicitly separate 640x360 hosted viewport"});
    parser.process(app);
    const auto media = parser.value("clip");
    const auto caseName = parser.value("case");
    const auto strategy = parser.value("strategy");
    const auto output = parser.value("output");
    const auto clipHash = fileDigest(media);
    const auto audio = qEnvironmentVariable("NICONEON_MPV_AO");
    if ((caseName != "none" && caseName != "zero" && caseName != "dense") ||
        (strategy != "ordinary" && strategy != "prepare") || output.isEmpty() || clipHash != mediaHash ||
        (audio != "null" && audio != "wasapi"))
        return 65;
#ifndef ARM_CANDIDATE
    if (strategy != "ordinary")
        return 65;
#endif

    const auto events = makeEvents(caseName);
    niconeon::CommentTimeline timeline(QStringLiteral("opening-probe"), events);
    niconeon::FilterEngine filters;
    const auto profile = niconeon::makeRuntimeProfile(niconeon::RuntimeProfile::High);
    const QSize viewport = parser.isSet("smoke") ? QSize{640, 360} : QSize{1280, 720};
    QElapsedTimer origin;
    origin.start();
#ifdef ARM_CANDIDATE
    StartupRasterProof proof({caseName, 0, 1, 0, 0});
    auto &controller = proof.controller;
#else
    DanmakuController controller;
#endif
    controller.setGlyphWarmupEnabled(false);
    controller.setViewportSize(viewport.width(), viewport.height());

    QQuickWindow window;
    window.resize(viewport);
    window.setColor(Qt::black);
    QObject::connect(&window, &QQuickWindow::beforeFrameBegin, &window, startupqa::frameBegin, Qt::DirectConnection);
    QObject::connect(&window, &QQuickWindow::frameSwapped, &window, startupqa::frameSwap, Qt::DirectConnection);
    auto *player = new MpvItem(window.contentItem());
    player->setSize(QSizeF(viewport));
    auto *overlay = new DanmakuRenderNodeItem(window.contentItem());
    overlay->setSize(QSizeF(viewport));
    overlay->setZ(1);
    overlay->setController(&controller);
    controller.setPlaybackPaused(false);
    QJsonArray errors;
    QJsonArray admissions;
    QSet<QString> liveIds;
    QSet<QString> firstAdmitted;
    QSet<QString> retiredIds;
    QJsonObject spriteById;
    qint64 nextMediaTick = 0;
    qint64 openUs = 0;
    qint64 openFixtureElapsedUs = 0;
    qint64 mediaReadyUs = 0;
    qint64 admittedTotal = 0;
    qint64 dropped = 0;
    qint64 coalesced = 0;
    QString timeoutPhase;
    QObject::connect(player, &MpvItem::errorOccurred, &window, [&](const QString &error) { errors.append(error); });
    auto tick = [&] {
        const auto sampled = player->positionMs();
        if (sampled > 0 && mediaReadyUs == 0)
            mediaReadyUs = startupqa::nowUs();
        for (; nextMediaTick <= std::min<qint64>(sampled, 2000); nextMediaTick += 40) {
            const auto batch = timeline.process({{nextMediaTick, false, false}}, filters, profile);
            if (!batch) {
                errors.append(batch.error().message);
                break;
            }
            dropped += batch->droppedComments;
            coalesced += batch->coalescedComments;
            QVariantList input;
            for (const auto &event : batch->emitComments) {
                input.append(QVariantMap{{"comment_id", event.commentId},
                                         {"user_id", event.userId},
                                         {"at_ms", event.atMs},
                                         {"text", event.text}});
                admissions.append(QJsonObject{{"id", event.commentId},
                                              {"at_ms", event.atMs},
                                              {"admission_checkpoint_ms", nextMediaTick},
                                              {"observed_mpv_ms", sampled},
                                              {"wall_us", startupqa::nowUs()},
                                              {"text", event.text}});
                ++admittedTotal;
            }
            if (!input.isEmpty()) {
                controller.appendComments(input, nextMediaTick);
#ifdef ARM_CANDIDATE
                proof.admissionAttempted = true;
#endif
            }
        }
#ifdef ARM_CANDIDATE
        proof.finishIfUseful();
        if (proof.initialDone)
            startupqa::setPreparationOwnsResult(false);
#endif
        QSet<QString> updated;
        for (const auto &row : controller.renderSnapshot()->instances) {
            updated.insert(row.commentId);
            firstAdmitted.insert(row.commentId);
            spriteById.insert(row.commentId, static_cast<qint64>(row.spriteId));
        }
        retiredIds.unite(liveIds - updated);
        liveIds = std::move(updated);
        const auto firstSwapUs = startupqa::firstVideoSwap();
        if (firstSwapUs && startupqa::nowUs() - firstSwapUs >= 3200000)
            app.quit();
    };

    QTimer ticker;
    ticker.setInterval(8);
    QObject::connect(&ticker, &QTimer::timeout, &window, tick);
    QTimer::singleShot(10000, Qt::PreciseTimer, &window, [&] {
        if (startupqa::firstVideoSwap())
            return;
        timeoutPhase = QStringLiteral("first_video_swap");
        app.quit();
    });
    // A late but in-budget startup still needs the full observation window.
    QTimer::singleShot(14500, Qt::PreciseTimer, &window, [&] {
        timeoutPhase = QStringLiteral("observation");
        app.quit();
    });
    window.show();
    const auto startUs = startupqa::nowUs();
#ifdef ARM_CANDIDATE
    if (strategy == "prepare") {
        const auto selected = selectWindow(events, filters);
        startupqa::setPreparationOwnsResult(!selected.keys.isEmpty());
        proof.prepare(selected.keys, origin);
    }
#endif
    // Both schedules open immediately. Prepared mode can only use genuine
    // lead time before the first live scene; it never pauses or changes media time.
    openUs = startupqa::nowUs();
    openFixtureElapsedUs = origin.nsecsElapsed() / 1000;
    if (!player->openFile(media)) {
        errors.append(QStringLiteral("openFile failed"));
        return 66;
    }
    tick();
    ticker.start();
    app.exec();
    ticker.stop();
    if (startupqa::firstVideoSwap() - startUs > 10000000)
        timeoutPhase = QStringLiteral("first_video_swap");
    const auto observed = window.size();
    const auto dpr = window.effectiveDevicePixelRatio();
    const auto finalPosition = player->positionMs();
    window.hide();
    window.releaseResources();
    QCoreApplication::processEvents();

    auto report = startupqa::report();
    report.insert("fixture_sha256", QString::fromLatin1(clipHash));
    report.insert("case", caseName);
    report.insert("strategy", strategy);
    report.insert("audio_output_option", audio);
    report.insert("hosted_smoke", parser.isSet("smoke"));
    report.insert("fixture_start_us", startUs);
    report.insert("open_request_us", openUs);
    report.insert("open_request_fixture_elapsed_us", openFixtureElapsedUs);
    report.insert("first_positive_media_observation_us", mediaReadyUs);
    report.insert("final_mpv_position_ms", finalPosition);
    report.insert("width", observed.width());
    report.insert("height", observed.height());
    report.insert("dpr", dpr);
    report.insert("expected_ids", events.size());
    report.insert("emitted_for_admission", admittedTotal);
    report.insert("timeline_dropped", dropped);
    report.insert("timeline_coalesced", coalesced);
    report.insert("admissions", admissions);
    report.insert("sprite_by_id", spriteById);
    report.insert("controller_admitted_ids", QJsonArray::fromStringList(firstAdmitted.values()));
    report.insert("retired_instance_ids", QJsonArray::fromStringList(retiredIds.values()));
    report.insert("errors", errors);
    report.insert("timed_out", !timeoutPhase.isEmpty());
    report.insert("timeout_phase", timeoutPhase);
#ifdef ARM_CANDIDATE
    report.insert("arm", "candidate");
    report.insert("prepared_worker_complete_relative_us", proof.workerPostedTime());
    report.insert("prepared_gui_ready_relative_us", proof.workerReadyUs);
    report.insert("prepared_images", proof.images);
    report.insert("prepared_bytes", proof.bytes);
    report.insert("prepared_images_reused", proof.reused);
#else
    report.insert("arm", "baseline");
#endif
    QSaveFile save(output);
    if (!save.open(QIODevice::WriteOnly) || save.write(QJsonDocument(report).toJson(QJsonDocument::Compact)) < 0 ||
        !save.commit())
        return 67;
    const bool ok = timeoutPhase.isEmpty() && errors.isEmpty() && !startupqa::hasMpvOptionsError() &&
                    startupqa::firstVideoSwap() && observed == viewport && qFuzzyCompare(dpr, 1.0) &&
                    admittedTotal == events.size() && firstAdmitted.size() == events.size() &&
                    report.value("trace_overflow").toInt() == 0;
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
