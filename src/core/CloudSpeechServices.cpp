#include "core/CloudSpeechServices.h"

#include "core/AppSettings.h"
#include "core/EndpointUrl.h"
#include "core/LocalModelCatalog.h"
#include "core/VocabularyLimit.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>

#include <algorithm>

namespace speecher {
namespace {

// The Whisper models' languages, for the services that run Whisper or speak
// as it does.
QStringList whisperLanguages()
{
    return findLocalModel(QStringLiteral("whisper-turbo"))->languages;
}

// The address as typed, https:// where it names no scheme.
QUrl typedCloudAddress(const QString &url)
{
    const QString trimmed = url.trimmed();
    return QUrl(trimmed.contains(QStringLiteral("://")) ? trimmed : QStringLiteral("https://") + trimmed);
}

QList<CloudSpeechService> buildServices()
{
    // Each row from the service's own documentation, fetched 2026-12-08.
    // Word error rates are Artificial Analysis' AA-WER v2.2 for the default
    // model, read the same day; OpenAI's is GPT Transcribe's, as ChatGPT's
    // rating in ProviderRatings.cpp.
    const QJsonObject empty;
    QList<CloudSpeechService> services;

    // developers.openai.com/api/docs/guides/speech-to-text
    services.append({
        .id = QStringLiteral("openai-api"),
        .label = QStringLiteral("OpenAI API"),
        .mark = QStringLiteral("openai"),
        .searchWords = QStringLiteral("ChatGPT GPT"),
        .baseUrl = QStringLiteral("https://api.openai.com"),
        .path = QStringLiteral("/v1/audio/transcriptions"),
        .models = {{QStringLiteral("gpt-transcribe"), QStringLiteral("GPT Transcribe")},
                   {QStringLiteral("gpt-6.3-astra"), QStringLiteral("GPT-6.3 Astra")}},
        .modelField = QStringLiteral("model"),
        // gpt-transcribe replaces `language` with `languages[]`.
        .languageField = QStringLiteral("languages[]"),
        .languages = whisperLanguages(),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("keywords[]"),
        // One keyword with these refuses the whole request.
        .forbiddenTermChars = QStringLiteral("<>\r\n"),
        .promptField = QStringLiteral("prompt"),
        // Uploads are limited to 25 MB, about 13 minutes of the WAV sent.
        .maxRequestBytes = 25'000'000,
        .checkPath = QStringLiteral("/v1/models"),
        .modelsPath = QStringLiteral("/v1/models"),
        // Astra takes audio on /responses instead of /audio/transcriptions.
        .modelsFilter = {QStringLiteral("gpt-transcribe"), QStringLiteral("gpt-6.3-astra")},
        .keyUrl = QStringLiteral("https://platform.openai.com/api-keys"),
        .wordErrorRate = 3.31,
    });
    // console.groq.com/docs/speech-to-text
    services.append({
        .id = QStringLiteral("groq"),
        .label = QStringLiteral("Groq"),
        .searchWords = QStringLiteral("Whisper"),
        .baseUrl = QStringLiteral("https://api.groq.com"),
        .path = QStringLiteral("/openai/v1/audio/transcriptions"),
        .models = {{QStringLiteral("whisper-large-v3-turbo"), QStringLiteral("Whisper Large v3 Turbo")},
                   {QStringLiteral("whisper-large-v3"), QStringLiteral("Whisper Large v3")}},
        .modelField = QStringLiteral("model"),
        .languageField = QStringLiteral("language"),
        .languages = whisperLanguages(),
        .vocabulary = CloudVocabulary::Prompt,
        .promptField = QStringLiteral("prompt"),
        // 25 MB on the free tier (100 MB on the developer tier).
        .maxRequestBytes = 25'000'000,
        .checkPath = QStringLiteral("/openai/v1/models"),
        .modelsPath = QStringLiteral("/openai/v1/models"),
        .modelsFilter = {QStringLiteral("whisper")},
        .keyUrl = QStringLiteral("https://console.groq.com/keys"),
    });
    // developers.deepgram.com/docs/pre-recorded-audio, /docs/keyterm,
    // /docs/language-detection
    services.append({
        .id = QStringLiteral("deepgram"),
        .label = QStringLiteral("Deepgram"),
        .searchWords = QStringLiteral("Nova"),
        .style = CloudRequestStyle::RawAudio,
        .baseUrl = QStringLiteral("https://api.deepgram.com"),
        .path = QStringLiteral("/v1/listen?smart_format=true"),
        .authPrefix = QStringLiteral("Token "),
        // Without a model Deepgram runs its old base model. Only Nova-3 and
        // Flux take keyterm (/docs/keyterm), so Nova-2 is not offered.
        .models = {{QStringLiteral("nova-3"), QStringLiteral("Nova-3")},
                   {QStringLiteral("nova-3-medical"), QStringLiteral("Nova-3 Medical")}},
        .modelField = QStringLiteral("model"),
        // Without a language Deepgram assumes English.
        .languageField = QStringLiteral("language"),
        .automaticField = QStringLiteral("detect_language"),
        .automaticValue = QStringLiteral("true"),
        .vocabulary = CloudVocabulary::Terms,
        // A comma inside one stays part of that term.
        .vocabularyField = QStringLiteral("keyterm"),
        // Files up to 2 GB.
        .maxRequestBytes = 2'000'000'000,
        .textPath = QStringLiteral("results.channels.0.alternatives.0.transcript"),
        .checkPath = QStringLiteral("/v1/projects"),
        .keyUrl = QStringLiteral("https://console.deepgram.com"),
    });
    // assemblyai.com/docs/dictation.md, /docs/dictation/language-selection.md
    services.append({
        .id = QStringLiteral("assemblyai"),
        .label = QStringLiteral("AssemblyAI"),
        .searchWords = QStringLiteral("Assembly Universal"),
        .style = CloudRequestStyle::AudioWithConfig,
        .baseUrl = QStringLiteral("https://dictation.assemblyai.com"),
        .path = QStringLiteral("/v1/transcribe"),
        // The raw key, no Bearer.
        .authPrefix = QString(),
        // The Dictation API runs one model and takes no model field.
        .languageField = QStringLiteral("language_codes"),
        .languageAsList = true,
        // Any other code is a 400. The list but for Xhosa (xh) and Zulu (zu),
        // which the app doesn't name; Automatic still hears them.
        .languages = languageCodes("af ar ca da de en es et fa fi fr gl he hi it ja ko mr nl nn no pt ro ru sv tr ur "
                                   "vi yue zh"),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("keyterms_prompt"),
        .fileField = QStringLiteral("audio"),
        .configPart = QStringLiteral("config"),
        .configContentType = QStringLiteral("application/json"),
        .configTemplate = empty,
        // The Dictation API takes up to 256 MB and 20 minutes
        // (assemblyai.com/docs/dictation.md); the minutes come first.
        .maxRequestBytes = 256'000'000,
        .maxAudioMinutes = 20,
        // No GET checks a key, so Test connection sends a short silence.
        .keyUrl = QStringLiteral("https://www.assemblyai.com/dashboard"),
    });
    // elevenlabs.io/docs/api-reference/speech-to-text/convert
    services.append({
        .id = QStringLiteral("elevenlabs"),
        .label = QStringLiteral("ElevenLabs"),
        .searchWords = QStringLiteral("Eleven Labs Scribe"),
        .baseUrl = QStringLiteral("https://api.elevenlabs.io"),
        .path = QStringLiteral("/v1/speech-to-text"),
        .authHeader = QStringLiteral("xi-api-key"),
        .authPrefix = QString(),
        .models = {{QStringLiteral("scribe_v3"), QStringLiteral("Scribe v3")},
                   {QStringLiteral("scribe_v2"), QStringLiteral("Scribe v2")}},
        .modelField = QStringLiteral("model_id"),
        .languageField = QStringLiteral("language_code"),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("keyterms"),
        // Past 100 terms each request bills at least 20 s.
        .maxTerms = 100,
        .maxTermChars = 50,
        .maxTermWords = 5,
        .forbiddenTermChars = QStringLiteral("<>{}[]\\"),
        // Files up to 5 GB and 15 hours.
        .maxRequestBytes = 5'000'000'000,
        .maxAudioMinutes = 15 * 60,
        .checkPath = QStringLiteral("/v1/models"),
        .keyUrl = QStringLiteral("https://elevenlabs.io/app/settings/api-keys"),
        .wordErrorRate = 1.95,
    });
    // openrouter.ai/docs/guides/overview/multimodal/stt
    services.append({
        .id = QStringLiteral("openrouter"),
        .label = QStringLiteral("OpenRouter"),
        .searchWords = QStringLiteral("Open Router Whisper"),
        .baseUrl = QStringLiteral("https://openrouter.ai"),
        .path = QStringLiteral("/api/v1/audio/transcriptions"),
        .models = {{QStringLiteral("openai/whisper-large-v3"), QStringLiteral("Whisper Large v3")}},
        .modelField = QStringLiteral("model"),
        .languageField = QStringLiteral("language"),
        .languages = whisperLanguages(),
        // Forwarded by OpenAI, Azure, Groq and Together, ignored by the rest.
        .vocabulary = CloudVocabulary::Prompt,
        .promptField = QStringLiteral("prompt"),
        // A multipart upload holds 25 MB.
        .maxRequestBytes = 25'000'000,
        // Its model listing answers without a key; this one needs it.
        .checkPath = QStringLiteral("/api/v1/key"),
        .modelsPath = QStringLiteral("/api/v1/models?output_modalities=transcription"),
        .keyUrl = QStringLiteral("https://openrouter.ai/settings/keys"),
    });
    // docs.mistral.ai/studio/audio/speech-to-text/transcribe-files
    services.append({
        .id = QStringLiteral("mistral"),
        .label = QStringLiteral("Mistral"),
        .searchWords = QStringLiteral("Mistral AI Voxtral"),
        .baseUrl = QStringLiteral("https://api.mistral.ai"),
        .path = QStringLiteral("/v1/audio/transcriptions"),
        .models = {{QStringLiteral("voxtral-mini-transcribe-3"), QStringLiteral("Voxtral Mini Transcribe")},
                   {QStringLiteral("voxtral-small-transcribe-3"), QStringLiteral("Voxtral Small Transcribe")}},
        .modelField = QStringLiteral("model"),
        // Anything but a two-letter code is a 422.
        .languageField = QStringLiteral("language"),
        .twoLetterLanguages = true,
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("context_bias"),
        .checkPath = QStringLiteral("/v1/models"),
        .modelsPath = QStringLiteral("/v1/models"),
        .modelsFilter = {QStringLiteral("transcribe")},
        .keyUrl = QStringLiteral("https://console.mistral.ai/api-keys"),
        .wordErrorRate = 2.22,
    });
    // docs.grok.com/developers/model-capabilities/audio/speech-to-text
    services.append({
        .id = QStringLiteral("xai"),
        .label = QStringLiteral("xAI"),
        .searchWords = QStringLiteral("Grok"),
        .baseUrl = QStringLiteral("https://api.x.ai"),
        .path = QStringLiteral("/v1/stt"),
        .models = {{QStringLiteral("grok-voice-transcribe-2.0"), QStringLiteral("Grok Voice Transcribe 2.0")}},
        .modelField = QStringLiteral("model"),
        .languageField = QStringLiteral("language"),
        // The codes the page names, but for Filipino (fil) and Norwegian
        // Bokmål (nb), which the app spells otherwise; Automatic still hears
        // them.
        .languages = languageCodes("ar bg bs ca cs da de el en es fa fi fr hi hr hu id it ja ko mk ms nl pl pt ro ru "
                                   "sk sv th tr uk ur vi yue zh"),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("keyterm"),
        .maxTerms = 100,
        .maxTermChars = 50,
        // Fields after the file may be ignored.
        .fileLast = true,
        // Files up to 500 MB.
        .maxRequestBytes = 500'000'000,
        .checkPath = QStringLiteral("/v1/models"),
        .keyUrl = QStringLiteral("https://console.x.ai"),
        .wordErrorRate = 2.29,
    });
    // aistudio.google.com/docs/transcribe, /docs/audio
    services.append({
        .id = QStringLiteral("gemini"),
        .label = QStringLiteral("Google Gemini"),
        .searchWords = QStringLiteral("Google"),
        .style = CloudRequestStyle::Base64Json,
        .baseUrl = QStringLiteral("https://generativelanguage.googleapis.com"),
        .path = QStringLiteral("/v1beta/interactions"),
        .authHeader = QStringLiteral("x-goog-api-key"),
        .authPrefix = QString(),
        .models = {{QStringLiteral("gemini-3.5-transcribe"), QStringLiteral("Gemini 3.5 Transcribe")},
                   {QStringLiteral("gemini-transcribe-1"), QStringLiteral("Gemini Transcribe 1")}},
        .modelField = QStringLiteral("model"),
        .modelPrefix = QStringLiteral("models/"),
        .languageField = QStringLiteral("generation_config.transcription_config.language_codes"),
        .languageAsList = true,
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("generation_config.transcription_config.custom_vocabulary"),
        // An inline request holds 20 MB, about 7.5 minutes as base64 WAV,
        // and an hour of audio: past it the audio is cut without an error.
        .maxRequestBytes = 20'000'000,
        .maxAudioMinutes = 60,
        .textPath = QStringLiteral("steps.0.content.0.text"),
        .checkPath = QStringLiteral("/v1beta/models"),
        .modelsPath = QStringLiteral("/v1beta/models"),
        .modelsFilter = {QStringLiteral("transcribe")},
        .keyUrl = QStringLiteral("https://aistudio.google.com/apikey"),
        .wordErrorRate = 2.60,
    });
    // learn.microsoft.com/azure/ai-services/speech-service/fast-transcription-create,
    // /mai-transcribe
    services.append({
        .id = QStringLiteral("azure-speech"),
        .label = QStringLiteral("Azure Speech"),
        .mark = QStringLiteral("azure"),
        .searchWords = QStringLiteral("Microsoft Azure AI Speech MAI"),
        .style = CloudRequestStyle::AudioWithConfig,
        .addressExample = QStringLiteral("https://your-resource.cognitiveservices.azure.com"),
        .path = QStringLiteral("/speechtotext/transcriptions:transcribe?api-version=2025-10-15"),
        .authHeader = QStringLiteral("Ocp-Apim-Subscription-Key"),
        .authPrefix = QString(),
        .models = {{QStringLiteral("MAI-Transcribe-2.5"), QStringLiteral("MAI-Transcribe 2.5")},
                   {QStringLiteral("MAI-Transcribe-2"), QStringLiteral("MAI-Transcribe 2")}},
        .modelField = QStringLiteral("enhancedMode.model"),
        // MAI-Transcribe takes one language code and detects it without.
        .languageField = QStringLiteral("locales"),
        .languageAsList = true,
        // MAI-Transcribe 2.5's list, but for Filipino (fil), Javanese (jv),
        // Norwegian Bokmål (nb) and Odia (or), which the app spells otherwise
        // or doesn't name; Automatic still hears them.
        .languages = languageCodes(
            "af ar as az bg bn bs ca cs cy da de el en es et fa fi fr gl gu he hi hr hu hy id is it ja kk kn "
            "ko lt lv mk ml mr ms my ne nl pa pl pt ro ru sk sl sr sv sw ta te th tr uk ur vi yue zh"),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("phraseList.phrases"),
        .fileField = QStringLiteral("audio"),
        .configPart = QStringLiteral("definition"),
        .configTemplate = QJsonObject{{QStringLiteral("enhancedMode"), QJsonObject{{QStringLiteral("enabled"), true}}}},
        // Fast transcription takes files under 500 MB and 5 hours.
        .maxRequestBytes = 500'000'000,
        .maxAudioMinutes = 5 * 60,
        .textPath = QStringLiteral("combinedPhrases.0.text"),
        // Lists the locales the resource transcribes, at no cost.
        .checkPath = QStringLiteral("/speechtotext/transcriptions/locales?api-version=2024-11-15"),
        .keyUrl = QStringLiteral("https://portal.azure.com"),
        .wordErrorRate = 1.95,
    });
    // docs.cohere.com/docs/transcribe, /reference/create-audio-transcription
    services.append({
        .id = QStringLiteral("cohere"),
        .label = QStringLiteral("Cohere"),
        .searchWords = QStringLiteral("Cohere Transcribe"),
        .baseUrl = QStringLiteral("https://api.cohere.com"),
        .path = QStringLiteral("/v2/audio/transcriptions"),
        .models = {{QStringLiteral("cohere-transcribe-2.0"), QStringLiteral("Cohere Transcribe 2")},
                   {QStringLiteral("cohere-transcribe-2.0-nano"), QStringLiteral("Cohere Transcribe 2 Nano")},
                   {QStringLiteral("cohere-transcribe-03-2026"), QStringLiteral("Cohere Transcribe")}},
        .modelField = QStringLiteral("model"),
        // Required: Automatic is not offered.
        .languageField = QStringLiteral("language"),
        .languages = languageCodes("ar de el en es fr it ja ko nl pl pt vi zh"),
        .detectsLanguage = false,
        // "The models don't support keyword prompting or custom vocabulary lists."
        // Files up to 25 MB.
        .maxRequestBytes = 25'000'000,
        .checkPath = QStringLiteral("/v1/models"),
        .modelsPath = QStringLiteral("/v1/models"),
        .modelsFilter = {QStringLiteral("transcribe")},
        .keyUrl = QStringLiteral("https://dashboard.cohere.com/api-keys"),
    });
    // learn.microsoft.com/azure/ai-foundry/openai/whisper-quickstart,
    // learn.microsoft.com/azure/foundry/reference/rest/audio-create-transcription
    services.append({
        .id = QStringLiteral("azure-openai"),
        .label = QStringLiteral("Azure OpenAI"),
        .mark = QStringLiteral("azure"),
        .searchWords = QStringLiteral("Microsoft GPT"),
        .addressExample = QStringLiteral("https://your-resource.openai.azure.com"),
        .path = QStringLiteral("/openai/v1/audio/transcriptions"),
        .authHeader = QStringLiteral("api-key"),
        .authPrefix = QString(),
        // The model is the person's deployment name.
        .models = {{QStringLiteral("gpt-transcribe"), QStringLiteral("GPT Transcribe")}},
        .modelField = QStringLiteral("model"),
        // gpt-transcribe's fields, as openai-api's; a deployment of whisper-1
        // or a gpt-4o model reads `language` and `prompt` instead.
        .languageField = QStringLiteral("languages[]"),
        .languages = whisperLanguages(),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("keywords[]"),
        .forbiddenTermChars = QStringLiteral("<>\r\n"),
        .promptField = QStringLiteral("prompt"),
        // Files up to 25 MB.
        .maxRequestBytes = 25'000'000,
        // Lists the base models, not the deployments, so not for choosing.
        .checkPath = QStringLiteral("/openai/v1/models"),
        .keyUrl = QStringLiteral("https://portal.azure.com"),
    });
    // docs.together.ai/docs/speech-to-text
    services.append({
        .id = QStringLiteral("together"),
        .label = QStringLiteral("Together AI"),
        .searchWords = QStringLiteral("Together Whisper Parakeet"),
        .baseUrl = QStringLiteral("https://api.together.ai"),
        .path = QStringLiteral("/v1/audio/transcriptions"),
        // Parakeet takes a prompt and ignores it.
        .models = {{QStringLiteral("openai/whisper-large-v3"), QStringLiteral("Whisper Large v3")},
                   {QStringLiteral("nvidia/parakeet-tdt-0.6b-v3"), QStringLiteral("Parakeet TDT 0.6B v3")}},
        .modelField = QStringLiteral("model"),
        .languageField = QStringLiteral("language"),
        .languages = whisperLanguages(),
        .vocabulary = CloudVocabulary::Prompt,
        .promptField = QStringLiteral("prompt"),
        // The model before the file.
        .fileLast = true,
        // Uploads up to 80 MB (1 GB by URL, which the app doesn't send) and
        // 4 hours.
        .maxRequestBytes = 80'000'000,
        .maxAudioMinutes = 4 * 60,
        .checkPath = QStringLiteral("/v1/models"),
        .keyUrl = QStringLiteral("https://api.together.ai/settings/api-keys"),
    });
    // docs.deepinfra.com/apis/speech
    services.append({
        .id = QStringLiteral("deepinfra"),
        .label = QStringLiteral("DeepInfra"),
        .searchWords = QStringLiteral("Deep Infra Whisper"),
        .baseUrl = QStringLiteral("https://api.deepinfra.com"),
        .path = QStringLiteral("/v1/openai/audio/transcriptions"),
        .models = {{QStringLiteral("openai/whisper-large-v3-turbo"), QStringLiteral("Whisper Large v3 Turbo")},
                   {QStringLiteral("openai/whisper-large-v3"), QStringLiteral("Whisper Large v3")}},
        .modelField = QStringLiteral("model"),
        .languageField = QStringLiteral("language"),
        .languages = whisperLanguages(),
        .vocabulary = CloudVocabulary::Prompt,
        .promptField = QStringLiteral("prompt"),
        .checkPath = QStringLiteral("/v1/openai/models"),
        .modelsPath = QStringLiteral("/v1/openai/models"),
        .modelsFilter = {QStringLiteral("whisper"), QStringLiteral("transcribe")},
        .keyUrl = QStringLiteral("https://deepinfra.com/dash/api_keys"),
    });
    // docs.speechmatics.com/api-ref/batch/create-a-new-job,
    // /speech-to-text/batch/synchronous, /speech-to-text/batch/language-identification
    services.append({
        .id = QStringLiteral("speechmatics"),
        .label = QStringLiteral("Speechmatics"),
        .searchWords = QStringLiteral("Melia"),
        .style = CloudRequestStyle::AudioWithConfig,
        .baseUrl = QStringLiteral("https://asr.api.speechmatics.com"),
        // Waits for the job in the same request, inside the inactivity limit,
        // and answers with the plain text under "txt".
        .path = QStringLiteral("/v2/jobs?wait=50&format=txt"),
        .models = {{QStringLiteral("melia-1"), QStringLiteral("Melia 1")}},
        .modelField = QStringLiteral("transcription_config.model"),
        .languageField = QStringLiteral("transcription_config.language"),
        // Melia 1 refuses "auto" and detects the language with "multi".
        .automaticField = QStringLiteral("transcription_config.language"),
        .automaticValue = QStringLiteral("multi"),
        .vocabulary = CloudVocabulary::Terms,
        .vocabularyField = QStringLiteral("transcription_config.additional_vocab"),
        .vocabularyObjectKey = QStringLiteral("content"),
        .fileField = QStringLiteral("data_file"),
        .configPart = QStringLiteral("config"),
        .configTemplate = QJsonObject{{QStringLiteral("type"), QStringLiteral("transcription")},
                                      {QStringLiteral("transcription_config"), QJsonObject()}},
        // A job's file must be under 1 GB
        // (docs.speechmatics.com/speech-to-text/batch/limits).
        .maxRequestBytes = 1'000'000'000,
        .textPath = QStringLiteral("txt"),
        .checkPath = QStringLiteral("/v2/jobs?limit=1"),
        .keyUrl = QStringLiteral("https://portal.speechmatics.com"),
    });
    return services;
}

} // namespace

const QList<CloudSpeechService> &cloudSpeechServices()
{
    static const QList<CloudSpeechService> services = buildServices();
    return services;
}

const CloudSpeechService *findCloudSpeechService(const QString &id)
{
    const QList<CloudSpeechService> &services = cloudSpeechServices();
    const auto found = std::find_if(services.cbegin(), services.cend(),
                                    [&id](const CloudSpeechService &service) { return service.id == id; });
    return found == services.cend() ? nullptr : &*found;
}

QString cloudAddressRefusal(const QString &url)
{
    const QUrl parsed = typedCloudAddress(url);
    if (parsed.host().isEmpty()) {
        return QStringLiteral("Enter an address with a host, such as https://speech.example.com.");
    }
    if (parsed.scheme() == QStringLiteral("https")) {
        return {};
    }
    if (parsed.scheme() == QStringLiteral("http") && isLocalNetworkServer(parsed.toString())) {
        return {};
    }
    return QStringLiteral("Use an https:// address. Only a server on this computer or your network can use http://, "
                          "which would send your key unencrypted.");
}

QString cloudAddressOrigin(const QString &url)
{
    if (!cloudAddressRefusal(url).isEmpty()) {
        return {};
    }
    return typedCloudAddress(url)
        .adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::RemoveUserInfo)
        .toString(QUrl::StripTrailingSlash);
}

QString cloudServiceAddress(const CloudSpeechService &service, const SpeechSettings &speech)
{
    const QString own = speech.cloudAddresses.value(service.id);
    return own.isEmpty() ? service.baseUrl : own;
}

QString cloudServiceKey(const SpeechSettings &speech, const QString &id)
{
    return speech.cloudKeys.value(id);
}

QString cloudServiceModel(const CloudSpeechService &service, const SpeechSettings &speech)
{
    const QString chosen = speech.services.choice(service.id).model;
    return chosen.isEmpty() ? service.defaultModel() : chosen;
}

QString cloudServiceProblem(const CloudSpeechService &service, const QString &address, const QString &key)
{
    if (address.isEmpty()) {
        return QStringLiteral("Enter your %1 resource's address.").arg(service.label);
    }
    if (key.isEmpty()) {
        return QStringLiteral("Add your %1 API key.").arg(service.label);
    }
    return {};
}

bool cloudServiceAdded(const SpeechSettings &speech, const QString &id)
{
    return !cloudServiceKey(speech, id).isEmpty() || speech.services.order.contains(id);
}

QStringList withoutUnaddedCloudServices(const QStringList &ids, const SpeechSettings &speech)
{
    QStringList kept;
    for (const QString &id : ids) {
        if (!findCloudSpeechService(id) || cloudServiceAdded(speech, id)) {
            kept.append(id);
        }
    }
    return kept;
}

QStringList cloudVocabularyTerms(const CloudSpeechService &service, const QStringList &terms)
{
    if (service.vocabulary == CloudVocabulary::None) {
        return {};
    }
    QStringList kept;
    for (const QString &term : terms) {
        if (kept.size() >= service.maxTerms) {
            break;
        }
        const bool forbidden = std::any_of(term.cbegin(), term.cend(),
                                           [&service](QChar c) { return service.forbiddenTermChars.contains(c); });
        const bool tooLong = service.maxTermChars > 0 && term.size() > service.maxTermChars;
        const bool tooManyWords = service.maxTermWords > 0 && VocabularyLimit::tokenCount(term) > service.maxTermWords;
        if (!forbidden && !tooLong && !tooManyWords) {
            kept.append(term);
        }
    }
    return kept;
}

QMap<QString, QString> parseCloudSpeechKeys(const QString &stored)
{
    QMap<QString, QString> keys;
    const QJsonObject object = QJsonDocument::fromJson(stored.toUtf8()).object();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (const QString key = it.value().toString().trimmed(); !key.isEmpty()) {
            keys.insert(it.key(), key);
        }
    }
    return keys;
}

QString storedCloudSpeechKeys(const QMap<QString, QString> &keys)
{
    QJsonObject object;
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        if (const QString key = it.value().trimmed(); !key.isEmpty()) {
            object.insert(it.key(), key);
        }
    }
    return object.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

} // namespace speecher
