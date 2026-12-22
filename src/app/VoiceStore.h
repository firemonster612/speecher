#pragma once

#include "core/VoicePrint.h"

#include <QDateTime>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>

#include <functional>

namespace speecher {

class SecretStore;

// Someone heard in a meeting, by its History Entry.
struct HeardVoice {
    qint64 meeting = 0;
    QDateTime at;
    // Whether the person said it is them, so this meeting teaches their voice,
    // which was only recognized otherwise.
    bool learned = false;
    // Without values until the meeting is over, or where they said too little.
    VoicePrint print;

    bool operator==(const HeardVoice &) const = default;
};

// Someone in a meeting who sounds like name, which is a question until the
// person answers; declined once they said no.
struct VoiceGuess {
    qint64 meeting = 0;
    QString speaker;
    QString name;
    bool declined = false;

    bool operator==(const VoiceGuess &) const = default;
};

struct VoiceMemory {
    // By name, the latest heard last.
    QMap<QString, QList<HeardVoice>> people;
    QList<VoiceGuess> guesses;

    bool operator==(const VoiceMemory &) const = default;
};

// The voices Speecher remembers, in one file only this computer reads: it is
// encrypted, with the key among the API keys in the keyring.
class VoiceStore final : public QObject {
    Q_OBJECT

public:
    // Without a file, the memory lasts as long as this.
    VoiceStore(const QString &file, SecretStore *secrets, QObject *parent = nullptr);

    // Whether the file is read, which waits for the keyring. A file that can't
    // be decrypted, its key lost, starts over.
    bool open();
    // Empty until open.
    const VoiceMemory &memory() const { return m_memory; }
    // Saves what change makes of the memory; false while it isn't open, or
    // where the file can't be written, which leaves the memory as it was.
    bool edit(const std::function<void(VoiceMemory &)> &change);

signals:
    // The memory changed, or its file was read once the keyring answered.
    void changed();

private:
    bool save(const VoiceMemory &memory);

    const QString m_file;
    SecretStore *m_secrets;
    bool m_open = false;
    VoiceMemory m_memory;
};

} // namespace speecher
