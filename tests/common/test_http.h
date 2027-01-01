#pragma once

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUrl>

namespace speecher::test {

inline QByteArray visitCallback(const QUrl &redirect, const QByteArray &query)
{
    QTcpSocket browser;
    browser.connectToHost(QHostAddress::LocalHost, quint16(redirect.port()));
    browser.write("GET " + redirect.path().toLatin1() + '?' + query + " HTTP/1.1\r\nHost: "
                  + redirect.authority().toLatin1() + "\r\n\r\n");
    if (!QTest::qWaitFor([&] { return browser.canReadLine(); }, 5000)) return {};
    return browser.readLine().trimmed();
}

inline int httpContentLength(const QByteArray &headers)
{
    for (const QByteArray &line : headers.split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.toLower().startsWith("content-length:")) {
            bool ok = false;
            const int value = trimmed.mid(QByteArrayLiteral("content-length:").size()).trimmed().toInt(&ok);
            return ok ? value : -1;
        }
    }
    return -1;
}

// The socket has buffered the headers and the whole Content-Length body (none
// without the header). Peeks, so the request stays readable.
inline bool hasWholeRequest(QTcpSocket *socket)
{
    const QByteArray buffered = socket->peek(socket->bytesAvailable());
    const int headerEnd = buffered.indexOf("\r\n\r\n");
    return headerEnd >= 0
        && buffered.size() >= headerEnd + 4 + qMax(0, httpContentLength(buffered.left(headerEnd)));
}

inline QByteArray readHttpRequest(QTcpSocket *socket, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs && !hasWholeRequest(socket)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        socket->waitForReadyRead(20);
    }
    return socket->readAll();
}

// Whether request is for 127.0.0.1:port, the origin a test gives the app.
// Another program may probe each new local port, as T3 Code does with a
// GET / for localhost; its requests are not the test's.
inline bool isRequestFor(const QByteArray &request, quint16 port)
{
    // Qt 6.7+ lowercases header names; older Qt sends them as written.
    const QByteArray headers = request.left(request.indexOf("\r\n\r\n") + 2).toLower();
    return headers.contains("\r\nhost: 127.0.0.1:" + QByteArray::number(port) + "\r\n");
}

// Whether the app has sent server a request, waiting up to waitMs with
// events running. Every pending connection is read: one with a request for
// another host (isRequestFor) is dropped, and the first from the app ends
// the wait. For asserting that none came, as what it reads is gone.
inline bool appRequestArrived(QTcpServer &server, int waitMs = 0)
{
    QElapsedTimer timer;
    timer.start();
    for (;;) {
        while (QTcpSocket *socket = server.nextPendingConnection()) {
            const QByteArray request = readHttpRequest(socket, 1000);
            socket->deleteLater();
            if (isRequestFor(request, server.serverPort())) return true;
        }
        if (timer.elapsed() >= waitMs) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        server.waitForNewConnection(20);
    }
}

inline QByteArray httpResponse(const QByteArray &status, const QByteArray &contentType, const QByteArray &body)
{
    return "HTTP/1.1 " + status + "\r\nContent-Type: " + contentType + "\r\nContent-Length: "
        + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

// A request's request line and headers, in lower case.
inline QByteArray headersOf(const QByteArray &request)
{
    return request.left(request.indexOf("\r\n\r\n")).toLower();
}

// Answers each request with the route's canned response and records the
// requests it saw. It never blocks the GUI thread: Qt's HTTP thread gets an
// upload's body from this thread, so a blocking read here stalls the request
// it is waiting for.
class FakeServer : public QObject {
public:
    FakeServer()
    {
        QVERIFY(m_server.listen(QHostAddress::LocalHost));
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    if (hasWholeRequest(socket)) answer(socket);
                });
            }
        });
    }

    // Responses for one route are used in order; the last one repeats.
    void route(const QByteArray &methodAndPath, const QByteArray &response)
    {
        m_routes[methodAndPath] << response;
    }

    QString origin() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()); }

    QJsonObject jsonBody(int index) const
    {
        const QByteArray &request = requests.at(index);
        return QJsonDocument::fromJson(request.mid(request.indexOf("\r\n\r\n") + 4)).object();
    }

    QList<QByteArray> requests;

private:
    void answer(QTcpSocket *socket)
    {
        const QByteArray request = socket->readAll();
        // Only a request for origin() is the test's; another is neither
        // recorded nor given a canned response.
        const bool forOrigin = isRequestFor(request, m_server.serverPort());
        if (forOrigin) requests << request;
        const QByteArray line = request.left(request.indexOf("\r\n"));
        const QByteArray route = line.split(' ').value(0) + ' ' + line.split(' ').value(1);
        const auto next = [this, &route] {
            QList<QByteArray> &queued = m_routes[route];
            return queued.size() > 1 ? queued.takeFirst() : queued.value(0);
        };
        const QByteArray response = forOrigin && m_routes.contains(route)
            ? next()
            : httpResponse("404 Not Found", "text/plain", "404 page not found for [" + line + "]");
        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QHash<QByteArray, QList<QByteArray>> m_routes;
};

} // namespace speecher::test
