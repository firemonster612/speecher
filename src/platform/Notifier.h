#pragma once

#include <QList>
#include <QObject>
#include <QString>

namespace speecher {

struct NotificationButton {
    QString id;
    QString text;
    // Pressing it shows a window, which macOS allows only a button that said
    // so beforehand.
    bool opensWindow = false;

    bool operator==(const NotificationButton &other) const = default;
};

struct Notification {
    // The caller's, for withdraw() and pressed().
    int id = 0;
    QString title;
    QString message;
    QList<NotificationButton> buttons;
    // It asks something: on screen for about half a minute, where the system
    // lets Speecher say, rather than the usual few seconds.
    bool asks = true;
};

// System notifications with buttons.
class Notifier : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    virtual void show(const Notification &notification) = 0;
    // Takes a notification off the screen, if it is still there.
    virtual void withdraw(int id) = 0;

signals:
    // button is empty for a press on the notification itself.
    void pressed(int id, const QString &button);
    // The system shows no notifications with buttons, or not this one.
    void failed(const speecher::Notification &notification);
};

} // namespace speecher
