#pragma once

#include "frontend/quick/host/HostSingleton.h"

#include <QObject>
#include <QQmlEngine>
#include <QVariant>

namespace speecher {

class ApplicationController;

// The UI's Voices singleton: the people Speecher knows by their voices, and
// who someone in a meeting may be. History.renameSpeaker names them.
class QuickVoices final : public QObject, public HostSingleton<QuickVoices> {
    Q_OBJECT
    QML_NAMED_ELEMENT(Voices)
    QML_SINGLETON
    // Whether this Speecher can, and whether the person lets it.
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool on READ on NOTIFY changed)
    // [{ name, learned (their voice is known, not only their name), meeting
    // (the last one they were heard in, its name; empty where it has none or
    // is deleted), at (when) }], by name.
    Q_PROPERTY(QVariantList people READ people NOTIFY changed)
    // Who speakers may be, until the person answers, by History Entry: whom one
    // without a name sounds like, and one Speecher named under that name:
    // { 12: { "Speaker 2": "Tomas", "Priya": "Priya" } }.
    Q_PROPERTY(QVariantMap guesses READ guesses NOTIFY changed)

public:
    explicit QuickVoices(ApplicationController *controller, QObject *parent = nullptr);

    bool available() const;
    bool on() const;
    QVariantList people() const;
    QVariantMap guesses() const;

    // speaker in the History Entry isn't who they sound like. Returns their
    // name now.
    Q_INVOKABLE QString decline(qint64 entry, const QString &speaker);
    Q_INVOKABLE void forget(const QString &name);

signals:
    void changed();

private:
    ApplicationController *m_controller;
};

} // namespace speecher
