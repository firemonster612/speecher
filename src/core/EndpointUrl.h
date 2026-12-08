#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>

namespace speecher {

// The URL as typed, without surrounding spaces or trailing slashes.
inline QString withoutTrailingSlashes(const QString &url)
{
    QString base = url.trimmed();
    while (base.endsWith(QLatin1Char('/'))) {
        base.chop(1);
    }
    return base;
}

// The server's origin: trailing slashes and /v1 segments removed.
inline QString endpointServerBase(const QString &url)
{
    QString base = withoutTrailingSlashes(url);
    while (base.endsWith(QStringLiteral("/v1"))) {
        base = withoutTrailingSlashes(base.chopped(3));
    }
    return base;
}

// Whether two endpoint URLs name the same server: one scheme, host and port,
// whatever their paths. A URL without a host names no server.
inline bool sameOrigin(const QString &first, const QString &second)
{
    const QUrl a(first.trimmed());
    const QUrl b(second.trimmed());
    const auto port = [](const QUrl &url) { return url.port(url.scheme() == QStringLiteral("https") ? 443 : 80); };
    return !a.host().isEmpty() && a.scheme() == b.scheme() && a.host() == b.host() && port(a) == port(b);
}

// A server on this computer or its network, which keeps answering without
// internet: localhost, a bare or .local name, or a private address.
inline bool isLocalNetworkServer(const QString &url)
{
    const QString host = QUrl(url).host().toLower();
    if (host.contains(QLatin1Char(':'))) {
        return host == QStringLiteral("::1") || host.startsWith(QStringLiteral("fc"))
            || host.startsWith(QStringLiteral("fd")) || host.startsWith(QStringLiteral("fe80"));
    }
    if (!host.contains(QLatin1Char('.')) || host.endsWith(QStringLiteral(".local"))
        || host.endsWith(QStringLiteral(".lan")) || host.endsWith(QStringLiteral(".home.arpa"))) {
        return true;
    }
    const QStringList parts = host.split(QLatin1Char('.'));
    QList<int> octets;
    for (const QString &part : parts) {
        bool number = false;
        octets.append(part.toInt(&number));
        if (!number) {
            return false;
        }
    }
    if (octets.size() != 4) {
        return false;
    }
    return octets[0] == 127 || octets[0] == 10 || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31)
        || (octets[0] == 192 && octets[1] == 168) || (octets[0] == 169 && octets[1] == 254);
}

inline QString endpointApiBase(const QString &url)
{
    const QString base = endpointServerBase(url);
    return base.isEmpty() ? QString() : base + QStringLiteral("/v1");
}

} // namespace speecher
