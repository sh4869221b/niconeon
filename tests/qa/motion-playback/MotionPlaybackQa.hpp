#pragma once

#include <QStringList>

class QOpenGLContext;
class QQuickWindow;
struct DanmakuRenderInstance;

namespace motionqa {
constexpr int maxIds = 16000;
constexpr int capReplayIds = 4609;
constexpr int feedStartMs = 1000;
qint64 now();
bool configure();
void stage(const char *name);
void attach(QQuickWindow *window);
int rate();
int seconds();
void offered(qsizetype count);
void profile(int fps, qsizetype emitCap, bool coalesce);
void media(qint64 position);
void playerError();
bool injectCap(qint64 position);
bool fadeCapWitness(qint64 position);
void source(qsizetype dropped, qsizetype coalesced, qsizetype emitted);
void guiDrop(qsizetype count);
void appendAttempt(QStringView id);
void activated(QStringView id);
void guiFrame(qint64 began);
void motionTick(int active);
void edit(qsizetype upserts, qsizetype removes, bool reset);
void coalescedEdit(bool coveredByReset);
void request(qsizetype upserts, qsizetype removes, bool reset, bool motion);
void acknowledgement(bool accepted);
void guiFallback();
void stampSnapshot(quint64 &sequence, qint64 &timeUs);
void synchronizedSnapshot(quint64 sequence, qint64 timeUs);
int overlayDelayMs();
bool overlayNextEvent();
void overlayReceived();
void overlayCoalesced();
void overlayDispatched(qint64 firstReceivedAtUs, qint64 latestReceivedAtUs);
void overlayUpdate();
void videoUpdate();
void geometry(const QVector<DanmakuRenderInstance> &instances, int width, int height, qreal dpr);
void draw(const QStringList &ids, qsizetype submitted);
void drawFallback();
void video(quint64 flags, int status, QOpenGLContext *context);
bool finishedMedia(qint64 position, int active);
void shutdownStarted();
void beforeTeardown();
int writeReport(int applicationStatus);
}
