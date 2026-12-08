#pragma once

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <functional>

namespace speecher {

struct HttpResult {
    // 0 when no HTTP response arrived; error then says why.
    int status = 0;
    QByteArray body;
    QString error;
};

// Waits for the reply send starts on a nested event loop, so it runs on a
// probe thread (runProviderProbe), never on the GUI thread.
inline HttpResult blockingRequest(const std::function<QNetworkReply *(QNetworkAccessManager &)> &send, int timeoutMs)
{
    QNetworkAccessManager network;
    QNetworkReply *reply = send(network);
    QEventLoop loop;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
    watchdog.start(timeoutMs);
    loop.exec();
    HttpResult result;
    if (!reply->isFinished()) {
        reply->abort();
        result.error = QStringLiteral("no answer within %1 s").arg(timeoutMs / 1000.0);
    } else {
        result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            result.error = reply->errorString();
        }
    }
    reply->deleteLater();
    return result;
}

inline HttpResult blockingGet(const QNetworkRequest &request, int timeoutMs)
{
    return blockingRequest([&request](QNetworkAccessManager &network) { return network.get(request); }, timeoutMs);
}

} // namespace speecher
