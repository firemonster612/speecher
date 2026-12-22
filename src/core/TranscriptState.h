#pragma once

#include <QList>
#include <QObject>
#include <QString>

namespace speecher {

class TranscriptState : public QObject {
    Q_OBJECT

public:
    explicit TranscriptState(QObject *parent = nullptr);

    QString text() const;
    QString partial() const;
    bool isEmpty() const;
    // The Spoken Language the last attempt whose words the transcript holds
    // listened for; empty before any words arrive.
    QString heardLanguage() const;

public slots:
    void clear();
    void setPartial(const QString &partial);
    void commitFinal(const QString &finalText);
    // Text from here on comes from a new speech attempt, listening for
    // spokenLanguage: the text so far stays when the attempt sends its whole
    // transcript.
    void startAttempt(const QString &spokenLanguage);
    // The current attempt's whole transcript, in place of what it sent before.
    // Cleaned-up text keeps its line breaks; a raw transcript breaks lines
    // only where the service cut it.
    void replaceAttemptFinals(const QString &attemptText, bool cleanedUp = false);

signals:
    void changed(const QString &text);

private:
    struct Piece {
        QString text;
        // Laid out in lines, such as a list or one item of it: beside it, a
        // space would run one line into the next.
        bool inLines = false;
    };

    QList<Piece> m_finals;
    QString m_partial;
    // The finals from before the current attempt.
    QList<Piece> m_attemptBase;
    QString m_attemptLanguage;
    QString m_heardLanguage;
};

} // namespace speecher
