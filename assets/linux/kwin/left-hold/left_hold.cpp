// SPDX-License-Identifier: MIT

#include <core/session.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <main.h>

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QFileInfo>
#include <QPointer>
#include <QVariantMap>

#include <unistd.h>

namespace Switchblade
{
namespace
{
constexpr auto WatchPath = "/org/anomalyco/Switchblade/LeftHold";
constexpr auto DialPath = "/org/anomalyco/Switchblade/Dial";
constexpr auto DialInterface = "org.anomalyco.Switchblade.Dial";

bool isSwitchbladeProcess(const QDBusPendingReply<QVariantMap> &reply)
{
    if (reply.isError()) {
        return false;
    }

    const QVariantMap credentials = reply.value();
    bool hasUid = false;
    const uint uid = credentials.value(QStringLiteral("UnixUserID")).toUInt(&hasUid);
    const uint pid = credentials.value(QStringLiteral("ProcessID")).toUInt();
    if (!hasUid || uid != getuid() || pid == 0) {
        return false;
    }

    const QFileInfo executable(QStringLiteral("/proc/%1/exe").arg(pid));
    const QString name = QFileInfo(executable.symLinkTarget()).fileName();
    return name == QStringLiteral("switchblade") || name == QStringLiteral("switchblade (deleted)");
}
}

class LeftHoldEffect final : public KWin::Effect, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.anomalyco.Switchblade.LeftHold")

public:
    LeftHoldEffect()
        : m_bus(QDBusConnection::sessionBus())
        , m_peerWatcher(QString(), m_bus, QDBusServiceWatcher::WatchForUnregistration)
        , m_session(KWin::kwinApp()->session())
    {
        connect(&m_peerWatcher, &QDBusServiceWatcher::serviceUnregistered, this, [this](const QString &peer) {
            if (peer == m_peer) {
                detach();
            }
        });
        connect(KWin::effects, &KWin::EffectsHandler::screenAboutToLock, this, [this] {
            m_screenLocking = true;
            cancelHold();
        });
        connect(KWin::effects, &KWin::EffectsHandler::screenLockingChanged, this, [this](bool locked) {
            m_screenLocking = locked;
            if (locked) {
                cancelHold();
            }
        });
        connect(KWin::effects, &KWin::EffectsHandler::sessionStateChanged, this, &LeftHoldEffect::checkActivity);
        if (m_session) {
            connect(m_session, &KWin::Session::activeChanged, this, &LeftHoldEffect::checkActivity);
            connect(m_session, &KWin::Session::awoke, this, &LeftHoldEffect::cancelHold);
        }
        m_registered = m_bus.registerObject(QString::fromLatin1(WatchPath), this, QDBusConnection::ExportScriptableSlots);
    }

    ~LeftHoldEffect() override
    {
        cancelHold();
        if (m_registered) {
            m_bus.unregisterObject(QString::fromLatin1(WatchPath));
        }
    }

    bool isActive() const override
    {
        return false;
    }

public Q_SLOTS:
    Q_SCRIPTABLE bool Watch()
    {
        if (!calledFromDBus()) {
            return false;
        }
        const QDBusMessage request = message();
        const QString peer = request.service();
        if (!peer.startsWith(QLatin1Char(':'))) {
            return false;
        }
        if (!m_peer.isEmpty()) {
            return peer == m_peer && !m_pending;
        }

        m_peer = peer;
        m_peerWatcher.setWatchedServices({peer});
        QDBusMessage credentials = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
            QStringLiteral("org.freedesktop.DBus"), QStringLiteral("GetConnectionCredentials"));
        credentials << peer;
        m_pending = new QDBusPendingCallWatcher(m_bus.asyncCall(credentials, 500), this);

        setDelayedReply(true);
        connect(m_pending, &QDBusPendingCallWatcher::finished, this, [this, request](QDBusPendingCallWatcher *pending) {
            bool allowed = false;
            if (pending == m_pending) {
                m_pending = nullptr;
                allowed = isSwitchbladeProcess(QDBusPendingReply<QVariantMap>(*pending));
                if (allowed) {
                    m_mouseConnection = connect(KWin::effects, &KWin::EffectsHandler::mouseChanged,
                                                this, &LeftHoldEffect::mouseChanged);
                } else {
                    detach();
                }
            }
            m_bus.send(request.createReply(QVariant(allowed)));
            pending->deleteLater();
        });
        return false; // The credentials callback replies to the caller.
    }

    Q_SCRIPTABLE void Unwatch()
    {
        if (calledFromDBus() && message().service() == m_peer) {
            cancelHold();
            detach();
        }
    }

private:
    bool canObserve() const
    {
        return m_session && m_session->isActive() && !m_screenLocking && !KWin::effects->isScreenLocked()
            && KWin::effects->sessionState() == KWin::SessionState::Normal;
    }

    void checkActivity()
    {
        if (!canObserve()) {
            cancelHold();
        }
    }

    void mouseChanged(const QPointF &, const QPointF &, Qt::MouseButtons buttons, Qt::MouseButtons oldButtons,
                      Qt::KeyboardModifiers modifiers, Qt::KeyboardModifiers oldModifiers)
    {
        if (buttons == oldButtons && modifiers == oldModifiers) {
            return;
        }
        if (!canObserve() || modifiers != Qt::NoModifier || (buttons != Qt::NoButton && buttons != Qt::LeftButton)) {
            cancelHold();
        } else if (buttons == Qt::LeftButton && oldButtons == Qt::NoButton) {
            m_leftDown = true;
            report(QStringLiteral("left-down"));
        } else if (m_leftDown && buttons == Qt::NoButton && oldButtons == Qt::LeftButton) {
            m_leftDown = false;
            report(QStringLiteral("left-up"));
        }
    }

    void report(const QString &edge)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(
            m_peer, QString::fromLatin1(DialPath), QString::fromLatin1(DialInterface), QStringLiteral("Report"));
        call << edge;
        m_bus.call(call, QDBus::NoBlock);
    }

    void cancelHold()
    {
        if (m_leftDown) {
            m_leftDown = false;
            report(QStringLiteral("left-cancel"));
        }
    }

    void detach()
    {
        disconnect(m_mouseConnection);
        m_mouseConnection = {};
        m_pending = nullptr;
        m_peerWatcher.setWatchedServices({});
        m_peer.clear();
        m_leftDown = false;
    }

    QDBusConnection m_bus;
    QDBusServiceWatcher m_peerWatcher;
    QPointer<KWin::Session> m_session;
    QString m_peer;
    QDBusPendingCallWatcher *m_pending = nullptr;
    QMetaObject::Connection m_mouseConnection;
    bool m_registered = false;
    bool m_screenLocking = false;
    bool m_leftDown = false;
};

KWIN_EFFECT_FACTORY(LeftHoldEffect, "metadata.json")
}

#include "left_hold.moc"
