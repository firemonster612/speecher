#include "platform/DesktopNotifier.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QVariantMap>

namespace speecher {
namespace {

const QString service = QStringLiteral("org.freedesktop.Notifications");
const QString path = QStringLiteral("/org/freedesktop/Notifications");
// What the specification calls a press on the notification itself.
const QString defaultAction = QStringLiteral("default");
constexpr int askingMs = 30000;

QDBusMessage call(const QString &method, const QVariantList &arguments = {})
{
    QDBusMessage message = QDBusMessage::createMethodCall(service, path, service, method);
    message.setArguments(arguments);
    return message;
}

} // namespace

DesktopNotifier::DesktopNotifier(QObject *parent)
    : Notifier(parent)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(service, path, service, QStringLiteral("ActionInvoked"), this, SLOT(actionInvoked(uint, QString)));
    bus.connect(service, path, service, QStringLiteral("ActivationToken"), this, SLOT(activationToken(uint, QString)));
    bus.connect(service, path, service, QStringLiteral("NotificationClosed"), this, SLOT(notificationClosed(uint)));
}

// Asked each time, as another service can take over the name.
void DesktopNotifier::show(const Notification &notification)
{
    m_serverIds.insert(notification.id, 0);
    auto *asked = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(call(QStringLiteral("GetCapabilities"))), this);
    connect(asked, &QDBusPendingCallWatcher::finished, this, [this, asked, notification] {
        asked->deleteLater();
        if (!m_serverIds.contains(notification.id)) {
            return;
        }
        const QDBusPendingReply<QStringList> capabilities = *asked;
        if (capabilities.isError() || !capabilities.value().contains(QLatin1String("actions"))) {
            m_serverIds.remove(notification.id);
            emit failed(notification);
            return;
        }
        send(notification);
    });
}

void DesktopNotifier::send(const Notification &notification)
{
    QStringList actions{defaultAction, QStringLiteral("Open Speecher")};
    for (const NotificationButton &button : notification.buttons) {
        actions << button.id << button.text;
    }
    const QString appId = QStringLiteral("io.github.firemonster612.speecher");
    auto *sent = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(
            call(QStringLiteral("Notify"),
                 {QStringLiteral("Speecher"), 0U, appId, notification.title, notification.message, actions,
                  QVariantMap{{QStringLiteral("desktop-entry"), appId}}, notification.asks ? askingMs : -1})),
        this);
    connect(sent, &QDBusPendingCallWatcher::finished, this, [this, sent, notification] {
        sent->deleteLater();
        const QDBusPendingReply<uint> serverId = *sent;
        if (serverId.isError()) {
            if (m_serverIds.remove(notification.id)) {
                emit failed(notification);
            }
        } else if (m_serverIds.contains(notification.id)) {
            m_serverIds.insert(notification.id, serverId.value());
        } else {
            // Withdrawn meanwhile.
            QDBusConnection::sessionBus().asyncCall(call(QStringLiteral("CloseNotification"), {serverId.value()}));
        }
    });
}

void DesktopNotifier::withdraw(int id)
{
    if (const uint serverId = m_serverIds.take(id)) {
        QDBusConnection::sessionBus().asyncCall(call(QStringLiteral("CloseNotification"), {serverId}));
    }
}

void DesktopNotifier::actionInvoked(uint serverId, const QString &action)
{
    if (const int id = m_serverIds.key(serverId)) {
        emit pressed(id, action == defaultAction ? QString() : action);
    }
}

// Comes just before the press it belongs to. On Wayland a window comes to the
// front only with it, and Qt takes it from here.
void DesktopNotifier::activationToken(uint serverId, const QString &token)
{
    if (m_serverIds.key(serverId)) {
        qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
    }
}

void DesktopNotifier::notificationClosed(uint serverId)
{
    if (const int id = m_serverIds.key(serverId)) {
        m_serverIds.remove(id);
    }
}

} // namespace speecher
