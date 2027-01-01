#include "providers/BrowserSignIn.h"

#include "providers/AntigravityAuth.h"
#include "providers/AntigravityGrant.h"
#include "providers/ClaudeCredentials.h"
#include "providers/ClaudeGrant.h"
#include "providers/ProviderProbe.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QPointer>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUrlQuery>

namespace speecher {
namespace {

constexpr int signInTimeoutMs = 5 * 60 * 1000;
constexpr qsizetype longestRequestBytes = 16 * 1024;

QString randomToken()
{
    quint32 words[12];
    QRandomGenerator::system()->fillRange(words);
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(words), sizeof words)
                                   .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

void answer(QTcpSocket *socket, const QByteArray &status, const QByteArray &text)
{
    const QByteArray page = "<!doctype html><title>Speecher</title><p>" + text + "</p>";
    socket->write("HTTP/1.1 " + status + "\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: "
                  + QByteArray::number(page.size()) + "\r\nConnection: close\r\n\r\n" + page);
    socket->disconnectFromHost();
}

} // namespace

BrowserSignIn::BrowserSignIn(Provider provider)
    : QObject(QCoreApplication::instance())
    , m_provider(provider)
    , m_company(provider == Provider::Google ? QStringLiteral("Google") : QStringLiteral("Claude"))
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        finish(QStringLiteral("%1 sign-in timed out. Please try again.").arg(m_company));
    });
    connect(&m_server, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readCallback(socket); });
        }
    });
}

BrowserSignIn *BrowserSignIn::gemini()
{
    static QPointer<BrowserSignIn> signIn;
    if (!signIn) signIn = new BrowserSignIn(Provider::Google);
    return signIn;
}

BrowserSignIn *BrowserSignIn::claude()
{
    static QPointer<BrowserSignIn> signIn;
    if (!signIn) signIn = new BrowserSignIn(Provider::Claude);
    return signIn;
}

void BrowserSignIn::signIn()
{
    if (signingIn()) return;
    const bool google = m_provider == Provider::Google;
    const quint16 port = google ? quint16(QUrl(antigravityRedirectUri).port()) : 0;
    if (!m_server.listen(QHostAddress::LocalHost, port)) {
        finish(QStringLiteral("Another app is using the port %1 sign-in returns to. Close it, then try again.").arg(m_company));
        return;
    }
    m_error.clear();
    m_state = randomToken();
    m_verifier = randomToken();
    const QUrl page = google ? antigravitySignInUrl(m_state, m_verifier)
                             : claudeSignInUrl(m_state, m_verifier, m_server.serverPort());
    if (!QDesktopServices::openUrl(page)) {
        finish(QStringLiteral("Could not open the %1 sign-in page.").arg(m_company));
        return;
    }
    m_timeout.start(signInTimeoutMs);
    emit changed();
}

void BrowserSignIn::cancelSignIn()
{
    if (signingIn()) finish({});
}

void BrowserSignIn::signOut()
{
    const bool removed = m_provider == Provider::Google ? AntigravityAuth::signOut() : ClaudeCredentials::signOut();
    finish(removed ? QString() : QStringLiteral("Could not remove the %1 sign-in.").arg(m_company));
}

void BrowserSignIn::readCallback(QTcpSocket *socket)
{
    const QByteArray request = socket->peek(longestRequestBytes);
    if (!request.contains("\r\n\r\n")) {
        if (request.size() >= longestRequestBytes) socket->abort();
        return;
    }
    socket->readAll();
    const QList<QByteArray> line = request.left(request.indexOf("\r\n")).split(' ');
    const QUrl url(QString::fromLatin1(line.value(1)));
    const QUrlQuery query(url);
    const bool google = m_provider == Provider::Google;
    const QString path = google ? QUrl(antigravityRedirectUri).path() : QStringLiteral("/callback");
    if (!m_server.isListening() || line.value(0) != "GET" || url.path() != path
        || query.queryItemValue(QStringLiteral("state")) != m_state) {
        answer(socket, "400 Bad Request", "This isn't the sign-in Speecher is waiting for.");
        return;
    }
    const QString code = query.queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
    answer(socket, "200 OK", code.isEmpty() ? m_company.toUtf8() + " sign-in didn't finish."
                                            : "Return to Speecher. You can close this tab.");
    const quint16 port = m_server.serverPort();
    m_server.close();
    if (code.isEmpty()) {
        finish(QStringLiteral("%1 sign-in didn't finish. Please try again.").arg(m_company));
        return;
    }
    m_timeout.stop();
    // A canceled or superseded exchange must never save its credentials.
    const QString state = m_state;
    runProviderProbe<SignInDocument>(
        this, this, [google, code, state, verifier = m_verifier, port] {
            return google ? AntigravityAuth::exchangeCode(code, verifier)
                          : ClaudeCredentials::exchangeCode(code, state, verifier, port);
        },
        [this, google, state](const SignInDocument &login) {
            if (state != m_state) return;
            auto failure = login.failure;
            if (!failure) failure = google ? AntigravityAuth::save(login.bytes) : ClaudeCredentials::save(login.bytes);
            finish(failure ? failure->message : QString());
        });
}

void BrowserSignIn::finish(const QString &error)
{
    m_state.clear();
    m_verifier.clear();
    m_server.close();
    m_timeout.stop();
    m_error = error;
    emit changed();
}

} // namespace speecher
