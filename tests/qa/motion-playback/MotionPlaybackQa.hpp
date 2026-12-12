#pragma once

#include <QStringList>

class QOpenGLContext;
class QQuickWindow;
struct DanmakuRenderInstance;

namespace motionqa {
constexpr int maxIds = 16000;
int capRows();
void retired(QStringView id);
void audio(const QString &output, bool valid, double avsync);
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
void guiReply(qint64 began);
void event(const char *name, qint64 value = 0, qint64 sequence = 0);
void workerEvent(const char *name, qint64 elapsedMs, qint64 sequence);
void published(const QVector<DanmakuRenderInstance> &instances, qreal width);
void motionTick(int active);
void edit(qsizetype upserts, qsizetype removes, bool reset);
void coalescedEdit(bool coveredByReset);
void request(qsizetype upserts, qsizetype removes, bool reset, bool motion);
void acknowledgement(bool accepted);
void guiFallback();
void geometry(const QVector<DanmakuRenderInstance> &instances, int width, int height, qreal dpr);
void draw(const QStringList &ids, qsizetype submitted);
void drawFallback();
void video(quint64 flags, int status, QOpenGLContext *context);
bool finishedMedia(qint64 position, int active);
void shutdownStarted();
void beforeTeardown();
int writeReport(int applicationStatus);
}
