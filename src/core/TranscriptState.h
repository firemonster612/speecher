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
    // The current attempt ended well: what it sent stays, whatever becomes of
    // the next. Where it had no words for what another had some, true, and
    // those are back.
    bool keepAttempt();
    // The service has answered all it heard so far. Should its stream end on
    // its own, keepAnswered() takes back what came since, which another
    // attempt hears again, as takeBackAttempt() does with the whole attempt.
    // Where that covers the audio of words taken back before, those are done
    // with.
    void markAnswered(bool coversTakenBack);
    void keepAnswered();
    // Takes back what the current attempt sent: another hears its audio. The
    // most any attempt taken back had is kept for restoreTakenBack(), which
    // puts it back where nothing better came, and says whether it did.
    void takeBackAttempt();
    bool restoreTakenBack();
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

    void takeBackTo(const QList<Piece> &stays);
    static QString joined(const QList<Piece> &pieces);

    QList<Piece> m_finals;
    QString m_partial;
    // The finals from before the current attempt.
    QList<Piece> m_attemptBase;
    // Those, and what markAnswered() found since.
    QList<Piece> m_answered;
    QString m_attemptLanguage;
    QString m_heardLanguage;
    QList<Piece> m_takenBack;
    QString m_takenBackLanguage;
};

} // namespace speecher
