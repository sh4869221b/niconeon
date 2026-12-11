#pragma once

#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#include <atomic>

class DanmakuController;
#ifdef NICONEON_RASTER_BACKLOG_DIAGNOSTIC
struct DanmakuBacklogRenderProbe;
#endif
class QSGNode;
class QQuickWindow;

class DanmakuRenderNodeItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(DanmakuController *controller READ controller WRITE setController NOTIFY controllerChanged)

  public:
    explicit DanmakuRenderNodeItem(QQuickItem *parent = nullptr);

#ifdef NICONEON_RASTER_BACKLOG_DIAGNOSTIC
    static DanmakuBacklogRenderProbe observeRasterBacklog(const QSGNode &node);
#endif
    DanmakuController *controller() const;
    void setController(DanmakuController *controller);

  signals:
    void controllerChanged();

  protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *updatePaintNodeData) override;

  private:
    void handleControllerRenderSnapshotChanged();
    void handleWindowChanged(QQuickWindow *window);
    void handleWindowFrameSwapped();

    QPointer<DanmakuController> m_controller;
    QMetaObject::Connection m_frameSwappedConnection;
    std::atomic_bool m_pendingPresentedFrame = false;
    qreal m_lastRenderDevicePixelRatio = 0.0;
};
