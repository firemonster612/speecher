#include "providers/CloudSpeechRequest.h"

#include "core/AppSettings.h"
#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/EndpointRequest.h"
#include "providers/PcmWav.h"

#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>

#include <algorithm>
#include <iterator>

namespace speecher {
namespace {

constexpr int sampleRateHz = 16000;

// Sets the value at a dotted path, making the objects on the way.
void setAt(QJsonObject &object, QStringView path, const QJsonValue &value)
{
    const qsizetype dot = path.indexOf(QLatin1Char('.'));
    if (dot < 0) {
        object.insert(path.toString(), value);
        return;
    }
    const QString key = path.left(dot).toString();
    QJsonObject child = object.value(key).toObject();
    setAt(child, path.mid(dot + 1), value);
    object.insert(key, child);
}

// The fields a request sets, each a name or path and its value, in order.
// A list value is a repeated field, or a JSON array.
struct Field {
    QString name;
    QJsonValue value;
};

// The language field, Automatic's where the service needs one, or none.
std::optional<Field> languageField(const CloudSpeechService &service, const QString &spokenLanguage)
{
    const QString code = requestedSpokenLanguage(spokenLanguage);
    if (code.isEmpty() || (service.twoLetterLanguages && code.size() != 2)) {
        if (service.automaticField.isEmpty()) return std::nullopt;
        return Field{service.automaticField, service.automaticValue};
    }
    if (service.languageField.isEmpty()) return std::nullopt;
    return Field{service.languageField, service.languageAsList ? QJsonValue(QJsonArray{code}) : QJsonValue(code)};
}

// What the upload carries besides the audio, in the order a form sends it.
QList<Field> fields(const CloudSpeechService &service, const CloudSpeechInput &input)
{
    QList<Field> fields;
    if (!service.modelField.isEmpty() && !input.model.isEmpty()) {
        fields.append({service.modelField, service.modelPrefix + input.model});
    }
    if (const std::optional<Field> language = languageField(service, input.spokenLanguage)) {
        fields.append(*language);
    }
    if (service.vocabulary == CloudVocabulary::Terms && !input.terms.isEmpty()) {
        QJsonArray terms;
        for (const QString &term : input.terms) {
            terms.append(service.vocabularyObjectKey.isEmpty()
                             ? QJsonValue(term)
                             : QJsonValue(QJsonObject{{service.vocabularyObjectKey, term}}));
        }
        fields.append({service.vocabularyField, terms});
    }
    // As for Your server: the terms, then the text before, which Whisper
    // reads last.
    QStringList prompt{service.vocabulary == CloudVocabulary::Prompt ? input.terms.join(QStringLiteral(", "))
                                                                     : QString(),
                       input.context};
    prompt.removeAll(QString());
    if (!service.promptField.isEmpty() && !prompt.isEmpty()) {
        fields.append({service.promptField, prompt.join(QStringLiteral(". "))});
    }
    return fields;
}

QHttpPart formPart(const QString &name, const QByteArray &value, const QString &contentType = {})
{
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"%1\"").arg(name));
    if (!contentType.isEmpty()) {
        part.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
    }
    part.setBody(value);
    return part;
}

QHttpPart audioPart(const QString &name, const QByteArray &wav)
{
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
    part.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"%1\"; filename=\"dictation.wav\"").arg(name));
    part.setBody(wav);
    return part;
}

QByteArray text(const QJsonValue &value)
{
    return value.toString().toUtf8();
}

// The row's template with every field set at its path.
QJsonObject jsonWith(QJsonObject object, const QList<Field> &fields)
{
    for (const Field &field : fields) {
        setAt(object, field.name, field.value);
    }
    return object;
}

QByteArray compact(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace

SpeechUpload cloudSpeechUpload(const CloudSpeechService &service, const CloudSpeechInput &input,
                               const QByteArray &pcm16kMono)
{
    QUrl url(input.address + service.path);
    const QList<Field> sent = fields(service, input);
    if (service.style == CloudRequestStyle::RawAudio) {
        QStringList query{url.query(QUrl::FullyEncoded)};
        for (const Field &field : sent) {
            const QJsonArray values = field.value.isArray() ? field.value.toArray() : QJsonArray{field.value};
            for (const QJsonValue &value : values) {
                // Encoded whole, so a comma or an ampersand stays in the value.
                query.append(QString::fromLatin1(QUrl::toPercentEncoding(field.name) + '='
                                                 + QUrl::toPercentEncoding(value.toString())));
            }
        }
        query.removeAll(QString());
        url.setQuery(query.join(QLatin1Char('&')), QUrl::StrictMode);
    }
    SpeechUpload upload{endpointRequest(url), nullptr, {}};
    if (!input.key.isEmpty()) {
        upload.request.setRawHeader(service.authHeader.toUtf8(), (service.authPrefix + input.key).toUtf8());
    }
    const QByteArray wav = wavFromPcm16Mono(pcm16kMono, sampleRateHz);
    switch (service.style) {
    case CloudRequestStyle::Multipart: {
        upload.parts = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        if (!service.fileLast) upload.parts->append(audioPart(service.fileField, wav));
        for (const Field &field : sent) {
            const QJsonArray values = field.value.isArray() ? field.value.toArray() : QJsonArray{field.value};
            for (const QJsonValue &value : values) {
                upload.parts->append(formPart(field.name, text(value)));
            }
        }
        if (service.fileLast) upload.parts->append(audioPart(service.fileField, wav));
        break;
    }
    case CloudRequestStyle::AudioWithConfig:
        upload.parts = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        upload.parts->append(audioPart(service.fileField, wav));
        upload.parts->append(
            formPart(service.configPart, compact(jsonWith(service.configTemplate, sent)), service.configContentType));
        break;
    case CloudRequestStyle::RawAudio:
        upload.request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
        upload.body = wav;
        break;
    case CloudRequestStyle::Base64Json: {
        QJsonObject body = jsonWith(service.configTemplate, sent);
        body.insert(QStringLiteral("input"),
                    QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("audio")},
                                           {QStringLiteral("data"), QString::fromLatin1(wav.toBase64())},
                                           {QStringLiteral("mime_type"), QStringLiteral("audio/wav")}}});
        upload.request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        upload.body = compact(body);
        break;
    }
    }
    const qsizetype size = upload.parts ? wav.size() : upload.body.size();
    if (service.maxRequestBytes > 0 && size > service.maxRequestBytes) {
        upload.refusal = QStringLiteral("the dictation is too long for one request, which takes at most %1 MB")
                             .arg(service.maxRequestBytes / 1'000'000);
    }
    return upload;
}

std::optional<QString> cloudSpeechTranscript(const CloudSpeechService &service, const QByteArray &body)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const QStringList steps = service.textPath.split(QLatin1Char('.'));
    const auto isIndex = [](const QString &step) {
        bool number = false;
        step.toInt(&number);
        return number;
    };
    const qsizetype lastList = std::distance(std::find_if(steps.crbegin(), steps.crend(), isIndex), steps.crend()) - 1;
    QJsonValue value = document.object();
    for (qsizetype i = 0; i < steps.size(); ++i) {
        if (!isIndex(steps[i])) {
            value = value.toObject().value(steps[i]);
            continue;
        }
        // An empty list before the last means the answer holds no transcript.
        if (i == lastList && value.isArray() && value.toArray().isEmpty()) {
            return QString();
        }
        value = value.toArray().at(steps[i].toInt());
    }
    return value.isString() ? std::optional(value.toString()) : std::nullopt;
}

CloudSpeechTranscriber::CloudSpeechTranscriber(const CloudSpeechService &service, QObject *parent,
                                               int inactivityTimeoutMs, int deadlineMs)
    : UploadSpeechTranscriber(service.label, parent, inactivityTimeoutMs, deadlineMs)
    , m_service(service)
{
}

std::optional<ProviderFailure> CloudSpeechTranscriber::prepare(const SpeechSettings &settings,
                                                               const AccountSettings &)
{
    if (const QString problem = cloudServiceProblem(m_service, settings); !problem.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable, problem};
    }
    return std::nullopt;
}

void CloudSpeechTranscriber::readSettings(const SpeechSettings &settings)
{
    m_input = {
        .address = cloudServiceAddress(m_service, settings),
        .key = cloudServiceKey(settings, m_service.id),
        .model = cloudServiceModel(m_service, settings),
        .spokenLanguage = settings.language,
        .terms = cloudVocabularyTerms(m_service, VocabularyLimit::limited(settings.vocabulary)),
    };
}

SpeechUpload CloudSpeechTranscriber::upload(const QByteArray &pcm, const QString &context) const
{
    CloudSpeechInput input = m_input;
    input.context = context;
    return cloudSpeechUpload(m_service, input, pcm);
}

std::optional<QString> CloudSpeechTranscriber::transcript(const QByteArray &body) const
{
    return cloudSpeechTranscript(m_service, body);
}

} // namespace speecher
