#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

namespace speecher {

// A program that holds the microphone.
struct MicrophoneUser {
    // What the system knows it by: a program's file name, or a bundle id.
    QString id;
    // As it calls itself to the sound system, where that has a name for it.
    QString name{};
    // 0 where the system doesn't say.
    qint64 processId = 0;

    bool operator==(const MicrophoneUser &other) const = default;
};

// Which programs hold the microphone, from what the system keeps about them:
// nothing here opens it. Speecher is never one of them.
class MicrophoneUsers : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // Off until asked; off, there are no users.
    virtual void setWatching(bool watching) = 0;
    virtual QList<MicrophoneUser> users() const = 0;
    // The titles of user's windows, asked each time. Empty where the system
    // doesn't let Speecher read them.
    virtual QStringList windowTitles(const MicrophoneUser &user) const = 0;

signals:
    // users may have changed.
    void changed();
};

} // namespace speecher
