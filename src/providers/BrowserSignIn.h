#pragma once

#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTimer>

namespace speecher {

// Each provider owns one loopback listener for its browser sign-in.
class BrowserSignIn final : public QObject {
    Q_OBJECT

public:
    static BrowserSignIn *gemini();
    static BrowserSignIn *claude();

    void signIn();
    void cancelSignIn();
    void signOut();
    bool signingIn() const { return !m_state.isEmpty(); }
    QString error() const { return m_error; }

signals:
    void changed();

private:
    enum class Provider { Google, Claude };
    explicit BrowserSignIn(Provider provider);
    void readCallback(QTcpSocket *socket);
    void finish(const QString &error);

    const Provider m_provider;
    const QString m_company;
    QTcpServer m_server;
    QTimer m_timeout;
    QString m_state;
    QString m_verifier;
    QString m_error;
};

} // namespace speecher
