#pragma once

// The pieces a speech upload to a server is built from, shared by Your
// server's request and the cloud speech services': the key's header, the
// prompt and the multipart form's parts.

#include <QHttpPart>
#include <QNetworkRequest>
#include <QString>
#include <QStringList>

namespace speecher {

// Puts the key in the request's header, after prefix; no header without a key.
inline void setKeyHeader(QNetworkRequest &request, const QString &key,
                         const QString &header = QStringLiteral("Authorization"),
                         const QString &prefix = QStringLiteral("Bearer "))
{
    if (!key.isEmpty()) {
        request.setRawHeader(header.toUtf8(), (prefix + key).toUtf8());
    }
}

// The prompt text a Whisper-style model reads before the audio: the
// vocabulary's terms, then the text heard before it, which it reads last.
inline QString speechPrompt(const QString &terms, const QString &context)
{
    QStringList prompt{terms, context};
    prompt.removeAll(QString());
    return prompt.join(QStringLiteral(". "));
}

// A form field, with a content type where one is given.
inline QHttpPart formPart(const QString &name, const QByteArray &value, const QString &contentType = {})
{
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"%1\"").arg(name));
    if (!contentType.isEmpty()) {
        part.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
    }
    part.setBody(value);
    return part;
}

// The recording as a WAV file in the form field name.
inline QHttpPart wavPart(const QString &name, const QByteArray &wav)
{
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
    part.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"%1\"; filename=\"dictation.wav\"").arg(name));
    part.setBody(wav);
    return part;
}

} // namespace speecher
