#include "providers/CloudSpeechRequest.h"

#include "core/AppSettings.h"
#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/BlockingHttp.h"
#include "providers/EndpointRequest.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/OpenAiRefiner.h"
#include "providers/PcmWav.h"
#include "providers/SpeechAudio.h"
#include "providers/SpeechUploadParts.h"

#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <iterator>

namespace speecher {
namespace {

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
    const QString prompt = speechPrompt(
        service.vocabulary == CloudVocabulary::Prompt ? input.terms.join(QStringLiteral(", ")) : QString(),
        input.context);
    if (!service.promptField.isEmpty() && !prompt.isEmpty()) {
        fields.append({service.promptField, prompt});
    }
    return fields;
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

// A length of audio as a person reads it: "20 minutes", "an hour", "4 hours".
QString audioMinutes(int minutes)
{
    if (minutes % 60 != 0) return QStringLiteral("%1 minutes").arg(minutes);
    return minutes == 60 ? QStringLiteral("an hour") : QStringLiteral("%1 hours").arg(minutes / 60);
}

bool isSuccess(int status)
{
    return status >= 200 && status < 300;
}

// A listed model that only streams over a socket, such as
// "voxtral-mini-transcribe-realtime-3" or "gemini-3.5-transcribe-live", so
// it takes no file.
bool isRealtimeOnly(const QString &modelId)
{
    static const QRegularExpression separators(QStringLiteral("[-_/.:]"));
    const QStringList words = modelId.toLower().split(separators);
    return words.contains(QStringLiteral("realtime")) || words.contains(QStringLiteral("live"));
}

} // namespace

QNetworkRequest cloudRequest(const CloudSpeechService &service, const QUrl &url, const QString &key)
{
    QNetworkRequest request = endpointRequest(url);
    setKeyHeader(request, key, service.authHeader, service.authPrefix);
    return request;
}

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
    SpeechUpload upload{cloudRequest(service, url, input.key), nullptr, {}};
    const QByteArray wav = wavFromPcm16Mono(pcm16kMono, kSpeechSampleRateHz);
    switch (service.style) {
    case CloudRequestStyle::Multipart: {
        upload.parts = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        if (!service.fileLast) upload.parts->append(wavPart(service.fileField, wav));
        for (const Field &field : sent) {
            const QJsonArray values = field.value.isArray() ? field.value.toArray() : QJsonArray{field.value};
            for (const QJsonValue &value : values) {
                upload.parts->append(formPart(field.name, text(value)));
            }
        }
        if (service.fileLast) upload.parts->append(wavPart(service.fileField, wav));
        break;
    }
    case CloudRequestStyle::AudioWithConfig:
        upload.parts = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        upload.parts->append(wavPart(service.fileField, wav));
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
    const QString tooLong = QStringLiteral("the dictation is too long for one request, which takes at most %1");
    if (service.maxRequestBytes > 0 && size > service.maxRequestBytes) {
        upload.refusal = tooLong.arg(QStringLiteral("%1 MB").arg(service.maxRequestBytes / 1'000'000));
    } else if (service.maxAudioMinutes > 0 && pcm16kMono.size() > qsizetype(service.maxAudioMinutes) * 60 * kSpeechBytesPerSecond) {
        upload.refusal = tooLong.arg(audioMinutes(service.maxAudioMinutes));
    }
    return upload;
}

EndpointCheck checkCloudSpeechService(const CloudSpeechService &service, const QString &address, const QString &key,
                                      int timeoutMs)
{
    if (const QString problem = cloudServiceProblem(service, address, key); !problem.isEmpty()) {
        return {false, problem, {}};
    }
    const auto authorized = [&](const QString &path) { return cloudRequest(service, QUrl(address + path), key); };
    HttpResult result;
    if (service.checkPath.isEmpty()) {
        const CloudSpeechInput input{.address = address, .key = key, .model = service.defaultModel()};
        const SpeechUpload upload = cloudSpeechUpload(service, input, QByteArray(kSpeechBytesPerSecond / 4, '\0'));
        result = blockingRequest(
            [&upload](QNetworkAccessManager &network) {
                QNetworkReply *reply = upload.parts ? network.post(upload.request, upload.parts)
                                                    : network.post(upload.request, upload.body);
                if (upload.parts) upload.parts->setParent(reply);
                return reply;
            },
            timeoutMs);
    } else {
        result = blockingGet(authorized(service.checkPath), timeoutMs);
    }
    if (result.status == 0) {
        return {false, QStringLiteral("Could not reach %1: %2").arg(service.label, result.error), {},
                CloudCheckFailure::Unreachable};
    }
    if (result.status == 401 || result.status == 403) {
        return {false, QStringLiteral("%1 refused the API key (HTTP %2).").arg(service.label).arg(result.status), {},
                CloudCheckFailure::KeyRefused, result.status};
    }
    if (!isSuccess(result.status)) {
        return {false,
                QStringLiteral("%1 answered HTTP %2: %3")
                    .arg(service.label)
                    .arg(result.status)
                    .arg(serverErrorMessage(result.body, result.error)),
                {},
                CloudCheckFailure::ServiceError,
                result.status};
    }
    QStringList models;
    if (!service.modelsPath.isEmpty()) {
        const HttpResult listing =
            service.modelsPath == service.checkPath ? result : blockingGet(authorized(service.modelsPath), timeoutMs);
        for (QString id : isSuccess(listing.status) ? modelIdsFromListing(listing.body) : QStringList()) {
            // Gemini names its models "models/<id>".
            if (!service.modelPrefix.isEmpty() && id.startsWith(service.modelPrefix)) {
                id = id.mid(service.modelPrefix.size());
            }
            const bool fits = service.modelsFilter.isEmpty()
                || std::ranges::any_of(service.modelsFilter,
                                       [&id](const QString &part) { return id.contains(part, Qt::CaseInsensitive); });
            if (fits && !isRealtimeOnly(id)) models.append(id);
        }
    }
    if (models.isEmpty()) {
        return {true, QStringLiteral("Connected."), {}};
    }
    return {true, QStringLiteral("Connected. Models available: %1.").arg(models.size()), models};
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
    if (const QString problem = cloudServiceProblem(m_service, cloudServiceAddress(m_service, settings),
                                                    cloudServiceKey(settings, m_service.id));
        !problem.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable, problem};
    }
    return std::nullopt;
}

void CloudSpeechTranscriber::startAttempt(quint64 id, const SpeechSettings &settings,
                                          const SpeechAttemptOptions &options)
{
    m_choice = settings.services.choice(m_service.id);
    m_cleanup = options.cleanup;
    UploadSpeechTranscriber::startAttempt(id, settings, options);
}

void CloudSpeechTranscriber::cancelAttempt(quint64 id)
{
    if (id == attemptId() && m_responding) {
        m_responding = false;
        m_astra->cancel();
    }
    UploadSpeechTranscriber::cancelAttempt(id);
}

bool CloudSpeechTranscriber::uploading() const
{
    return m_responding || UploadSpeechTranscriber::uploading();
}

void CloudSpeechTranscriber::postAudio(const QByteArray &pcm, const QString &context)
{
    if (m_service.id != QStringLiteral("openai-api") || !isAstraSpeechModel(m_choice.model)) {
        UploadSpeechTranscriber::postAudio(pcm, context);
        return;
    }
    if (!m_astra) {
        m_astra = new OpenAiRefiner(this, 60000, 300000);
        connect(m_astra, &OpenAiRefiner::completed, this, [this](const QString &text) {
            m_responding = false;
            acceptTranscript(text);
        });
        connect(m_astra, &OpenAiRefiner::failed, this, [this](const ProviderFailure &failure) {
            m_responding = false;
            rejectUpload(failure);
        });
    }
    const OpenAiAuth auth{.ok = true, .bearerToken = m_input.key,
                          .endpointBase = m_input.address + QStringLiteral("/v1")};
    RefinementContext cleanupContext = m_cleanup ? m_cleanup->context : RefinementContext{};
    if (m_cleanup && m_cleanup->addScreenshotContext) {
        m_cleanup->addScreenshotContext(cleanupContext);
    }
    ServiceChoice choice = m_choice;
    if (m_cleanup) {
        choice.effort = m_cleanup->effort;
    }
    m_responding = true;
    m_astra->transcribe(pcm, requestedSpokenLanguage(m_input.spokenLanguage),
                        m_cleanup ? m_cleanup->vocabulary : m_input.terms, auth, choice,
                        m_cleanup ? m_cleanup->style : QString(),
                        cleanupContext, m_cleanup.has_value());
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
