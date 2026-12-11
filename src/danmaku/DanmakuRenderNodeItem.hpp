#pragma once

#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
#include <QSharedPointer>
#endif
#include <atomic>

class DanmakuController;
class QSGNode;
class QQuickWindow;

class DanmakuRenderNodeItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(DanmakuController *controller READ controller WRITE setController NOTIFY controllerChanged)

  public:
    explicit DanmakuRenderNodeItem(QQuickItem *parent = nullptr);
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
    void setMailboxPhaseTimings(QSharedPointer<struct MailboxPhaseTimings> timings) {
        m_phaseTimings = std::move(timings);
    }
    void setMailboxLiveAtlasAudit(QSharedPointer<struct MailboxLiveAtlasAudit> audit) {
        m_liveAtlasAudit = std::move(audit);
    }
    void setMailboxAtlasReplay(QSharedPointer<struct MailboxAtlasReplay> replay) {
        m_atlasReplay = std::move(replay);
    }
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
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
    QSharedPointer<struct MailboxPhaseTimings> m_phaseTimings;
    QSharedPointer<struct MailboxAtlasReplay> m_atlasReplay;
    QSharedPointer<struct MailboxLiveAtlasAudit> m_liveAtlasAudit;
#endif
};
