#pragma once

#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#include <atomic>

class DanmakuController;
class QSGNode;
class QQuickWindow;

class DanmakuRenderNodeItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(DanmakuController *controller READ controller WRITE setController NOTIFY controllerChanged)

  public:
    explicit DanmakuRenderNodeItem(QQuickItem *parent = nullptr);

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
    void invalidateControllerBinding();

    QPointer<DanmakuController> m_controller;
    QMetaObject::Connection m_frameSwappedConnection, m_beforeGuiSyncConnection;
    QMetaObject::Connection m_controllerDestroyedConnection;
    quint64 m_controllerBinding = 1;
    std::atomic<quint64> m_pendingPresentedBinding = 0;
    qreal m_lastRenderDevicePixelRatio = 0.0;
};
