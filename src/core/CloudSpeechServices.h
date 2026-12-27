#pragma once

// The named cloud speech services: one row per service, each a speech
// Service of its own (ProviderId::Cloud) with its own key, model and
// address. A row says everything that differs between them, from what the
// request looks like to how the key is checked; the request code in
// providers/CloudSpeechRequest reads it. Data only: the UI words it.
// docs/research and the research report of 2026-12-08 have where each fact
// comes from; every row was built from the service's documentation, never
// against the live service.

#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace speecher {

struct SpeechSettings;

// How a service takes the audio.
enum class CloudRequestStyle {
    // OpenAI's audio transcriptions: multipart form fields with the WAV as
    // `file` (fileField).
    Multipart,
    // Multipart with the WAV in one part and a JSON config in another
    // (AssemblyAI, Azure Speech, Speechmatics).
    AudioWithConfig,
    // The WAV as the whole body, the options in the query (Deepgram).
    RawAudio,
    // A JSON body with the WAV in base64 (Gemini).
    Base64Json,
};

// How a service takes the Vocabulary's spellings.
enum class CloudVocabulary {
    None,
    // Joined into the prompt text (promptField).
    Prompt,
    // A list: a repeated form field or query parameter, or a JSON array.
    Terms,
};

struct CloudModel {
    // The id the service's API takes.
    QString id;
    QString label;
};

struct CloudSpeechService {
    // The id an order stores, short and stable: "groq".
    QString id;
    QString label;
    // Its company's mark in the UI's brands.js, where that isn't the id.
    QString mark{};
    // What else people call it, for search: its company, its models.
    QString searchWords;
    CloudRequestStyle style = CloudRequestStyle::Multipart;
    // The service's origin. Empty where the person's own resource names the
    // host (Azure), so it needs an address (needsAddress).
    QString baseUrl{};
    // What the person's address looks like, for a service that needs one.
    QString addressExample{};
    // The request's path on the origin, with any query it always sends.
    QString path;
    // The key's header and what goes before the key in it.
    QString authHeader = QStringLiteral("Authorization");
    QString authPrefix = QStringLiteral("Bearer ");
    // The models offered until a check lists the service's own, the default
    // first. Empty for a service with no model to choose.
    QList<CloudModel> models{};
    // Where the model goes: a form field, a query parameter or a dotted JSON
    // path; empty for a service that takes none.
    QString modelField{};
    // Strip from model ids returned by the listing, "models/" for Gemini.
    QString modelPrefix{};
    // Where the language code goes, as modelField; empty sends none.
    QString languageField;
    // The code goes as a one-element JSON array.
    bool languageAsList = false;
    // Only two-letter codes are taken: a longer one is left out, so the
    // service detects the language.
    bool twoLetterLanguages = false;
    // What Automatic sends, where the service needs a value for it, and
    // where: a field, parameter or path as languageField. Empty leaves the
    // language out.
    QString automaticField{};
    QString automaticValue{};
    // The codes the service listens for, without Automatic; empty takes any.
    QStringList languages{};
    // Whether it detects the language itself, so Automatic is offered.
    bool detectsLanguage = true;
    CloudVocabulary vocabulary = CloudVocabulary::None;
    // Terms: the repeated field, query parameter or JSON path.
    QString vocabularyField{};
    // Terms as JSON objects with the term under this key, as Speechmatics
    // takes them; empty for plain strings.
    QString vocabularyObjectKey{};
    int maxTerms = 100;
    // Longer terms are left out; 0 for no limit.
    int maxTermChars = 0;
    int maxTermWords = 0;
    // Characters a term may not hold: one is left out.
    QString forbiddenTermChars{};
    // The form field that takes text before the audio, the end of what was
    // heard so far in a Recording, and the terms for Prompt; empty for none.
    QString promptField{};
    // Multipart: the audio's field, and whether it goes after every other
    // field rather than first.
    QString fileField = QStringLiteral("file");
    bool fileLast = false;
    // AudioWithConfig: the config part's name and content type (empty for
    // none), and the JSON it starts from. Base64Json: the body it starts
    // from, with the audio part at the front of `input`.
    QString configPart{};
    QString configContentType{};
    QJsonObject configTemplate{};
    // The largest request the service takes, in bytes; a longer dictation is
    // refused before it is sent. 0 for none known.
    qsizetype maxRequestBytes = 0;
    // The longest audio the service takes in one request, in minutes; a
    // longer dictation is refused before it is sent, as for maxRequestBytes.
    // 0 for none known.
    int maxAudioMinutes = 0;
    // Where the transcript is in the answer, a dotted path with array
    // indexes ("results.channels.0.alternatives.0.transcript"). Only the
    // last list on it may be empty, for no words heard.
    QString textPath = QStringLiteral("text");
    // Test connection: a GET on the origin that needs the key and costs no
    // audio. Empty for a service with none, which is sent a short silence.
    QString checkPath{};
    // A GET listing the service's models, the same as checkPath or another
    // path; empty where the service lists none for speech.
    QString modelsPath{};
    // A listed model is offered when its id holds one of these: the models
    // the fields above reach. One that only streams (realtime, live) never
    // is, as it takes no file.
    QStringList modelsFilter{};
    // Where a person makes a key.
    QString keyUrl;
    // Artificial Analysis' word error rate for the default model, where it
    // gives one.
    std::optional<double> wordErrorRate{};

    bool needsAddress() const { return baseUrl.isEmpty(); }
    QString markName() const { return mark.isEmpty() ? id : mark; }
    QString defaultModel() const { return models.isEmpty() ? QString() : models.first().id; }
};

// Every row, in the order the research report ranks them.
const QList<CloudSpeechService> &cloudSpeechServices();
// The row for an id, or null for one that is no cloud service.
const CloudSpeechService *findCloudSpeechService(const QString &id);

// The address requests go to: the person's, as an origin, else the row's.
// Empty for a service that needs one the person has not given.
QString cloudServiceAddress(const CloudSpeechService &service, const SpeechSettings &speech);
// An address as stored: the URL's scheme, host and port, https:// where it
// was typed without one. Empty for one cloudAddressRefusal refuses.
QString cloudAddressOrigin(const QString &url);
// Why an address can't be stored, as a person reads it, empty when it can:
// it has no host, or it isn't https:// and isn't http:// to a server on this
// computer or its network (isLocalNetworkServer), so the key would travel
// unencrypted.
QString cloudAddressRefusal(const QString &url);
// The service's key from the settings' cloud keys, empty when none is saved.
QString cloudServiceKey(const SpeechSettings &speech, const QString &id);
// The model the service runs: its entry's in the order, else its default.
QString cloudServiceModel(const CloudSpeechService &service, const SpeechSettings &speech);
// What stops the service before any request, as a person reads it: no
// address where it needs one, then no key. Empty when neither.
QString cloudServiceProblem(const CloudSpeechService &service, const QString &address, const QString &key);
// Whether the person added the service: it has a key, or it is in the
// speech order. Only an added service is offered or counted.
bool cloudServiceAdded(const SpeechSettings &speech, const QString &id);
// ids without the cloud services the person has not added.
QStringList withoutUnaddedCloudServices(const QStringList &ids, const SpeechSettings &speech);

// The spellings the service gets from terms, already capped by
// VocabularyLimit::limited: none for a service that takes none, else those
// within its limits, without a forbidden character, in order.
QStringList cloudVocabularyTerms(const CloudSpeechService &service, const QStringList &terms);

// The stored value of the secret that holds every cloud key, a JSON object
// from service id to key, and back. A key that is empty is left out.
QMap<QString, QString> parseCloudSpeechKeys(const QString &stored);
QString storedCloudSpeechKeys(const QMap<QString, QString> &keys);

} // namespace speecher
