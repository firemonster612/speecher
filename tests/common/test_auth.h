#pragma once

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

namespace speecher::test {

inline bool writeJsonCredentials(const QString &path,
                                 const QString &accessToken,
                                 const QDateTime &expiresAt,
                                 const QString &refreshToken = {})
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        QJsonObject oauth{
            {QStringLiteral("accessToken"), accessToken},
            {QStringLiteral("refreshToken"), refreshToken},
            {QStringLiteral("expiresAt"), double(expiresAt.toMSecsSinceEpoch())},
        };
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("claudeAiOauth"), oauth}}).toJson());
        return true;
    }

inline QString writeFakeClaudeScript(const QString &path, const QString &body)
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return {};
        }
        QTextStream stream(&file);
        stream << "#!/bin/sh\n" << body;
        file.close();
        QFile::setPermissions(path,
                              QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                  | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                  | QFileDevice::ReadOther | QFileDevice::ExeOther);
        return path;
    }

inline QString jwtWithExpiry(const QDateTime &expiresAt)
    {
        const QByteArray header = QJsonDocument(QJsonObject{{QStringLiteral("alg"), QStringLiteral("none")}}).toJson(QJsonDocument::Compact)
                                      .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        const QByteArray payload = QJsonDocument(QJsonObject{{QStringLiteral("exp"), double(expiresAt.toSecsSinceEpoch())}}).toJson(QJsonDocument::Compact)
                                       .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        return QString::fromLatin1(header + "." + payload + ".");
    }

inline bool writeCliProxyAccount(const QString &directory,
                                 const QString &fileName,
                                 const QString &type,
                                 const QString &accessToken,
                                 const QDateTime &expired,
                                 bool disabled = false)
    {
        QFile file(QDir(directory).filePath(fileName));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        file.write(QJsonDocument(QJsonObject{
                                     {QStringLiteral("type"), type},
                                     {QStringLiteral("access_token"), accessToken},
                                     {QStringLiteral("refresh_token"), QStringLiteral("refresh-") + accessToken},
                                     {QStringLiteral("account_id"), QStringLiteral("acct")},
                                     {QStringLiteral("disabled"), disabled},
                                     {QStringLiteral("expired"), expired.toString(Qt::ISODate)},
                                 })
                       .toJson());
        return true;
    }

inline bool writeCodexAuth(const QString &homePath, const QString &accessToken)
    {
        QDir dir(homePath);
        if (!dir.mkpath(QStringLiteral(".codex"))) {
            return false;
        }
        QFile file(dir.filePath(QStringLiteral(".codex/auth.json")));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        QJsonObject tokens{
            {QStringLiteral("access_token"), accessToken},
            {QStringLiteral("refresh_token"), QStringLiteral("codex-refresh-token")},
            {QStringLiteral("account_id"), QStringLiteral("acct")},
        };
        file.write(QJsonDocument(QJsonObject{
                                      {QStringLiteral("auth_mode"), QStringLiteral("chatgpt")},
                                      {QStringLiteral("tokens"), tokens},
                                  })
                       .toJson());
        return true;
    }

} // namespace speecher::test
