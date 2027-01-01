#pragma once

#include "frontend/quick/host/HostSingleton.h"

#include <QObject>
#include <QQmlEngine>
#include <QVariantList>
#include <QVariantMap>

namespace speecher {

class ApplicationController;
class QuickSettings;

// The UI's Models singleton: what core knows about the providers that hear
// and clean up dictation, and about running models on this computer. The
// speech and refinement providers come from the registry with where each
// stands (ProviderReadiness) and how each rates (ProviderRatings); the Local
// Model catalog, downloads and Speed Tests, the hardware, the Local Runners,
// the Ollama cleanup-model pull and both servers' connection checks
// come from the controller's LocalSetup, so they outlive the window. Data
// only, as plain values; the UI words it (ModelText). Every list but
// downloads changes through changed(), which fires only when something did.
class QuickModels final : public QObject, public HostSingleton<QuickModels> {
    Q_OBJECT
    QML_NAMED_ELEMENT(Models)
    QML_SINGLETON
    // [{id, label, signsIn, state, problem}] in the registry's order, a cloud
    // service only once added (cloudServices). state is ready, unknown
    // (nothing seen says whether it works, such as a sign-in nobody has
    // checked, a server not yet tested or cloud keys the keyring has not
    // answered for), offline, signedOut, noModel, noRunner, noServer (no
    // server URL, or no address for a cloud service that needs one), noKey
    // (a cloud service with no key), checkFailed (the server's or cloud
    // service's last connection check failed) or language; problem is core's
    // sentence for any but ready and unknown. Each also has signInChecking and
    // signInCheckFailure, setup's sign-in check apart from the state: whether
    // it runs, and why the last one couldn't reach the service, and
    // languages, the codes core says it listens for (spokenLanguages, without
    // Automatic; a Local Model's are the chosen model's), detects, whether it
    // offers Automatic, and spokenLanguage, the one it listens for in the
    // chain: the Spoken Language as the primary, its own as a fallback
    // (chainSpeechSettings). Gemini's also has model, as saved, and runs, what
    // stands in where the sign-in doesn't offer that.
    Q_PROPERTY(QVariantList speechServices READ speechServices NOTIFY changed)
    // As speechServices, each with readsScreenshots.
    Q_PROPERTY(QVariantList refinementProviders READ refinementProviders NOTIFY changed)
    // Every named cloud speech service (CloudSpeechServices.h), in its
    // table's order, added or not: {id, label, searchWords, added, keySaved,
    // state, problem, models, model, languages, detects, bars, keyUrl,
    // needsAddress, address, takesVocabulary, checkSendsAudio, check}.
    // searchWords is what else people call it, for search. added is true
    // once it has a key or is in the speech order, and only then is it among
    // speechServices; keySaved whether a key is saved (false while the
    // keyring has not answered). state and problem are as speechServices'.
    // models is [{id, label, default}]: the service's own list from its last
    // check, where it lists them, else the built-in one; model the one it
    // runs, its entry's in the order or the default. languages are the codes
    // it listens for, empty for any; detects whether it offers Automatic.
    // bars as speechRatings' (accuracy only, or none). keyUrl is where a
    // person makes a key. needsAddress says it has no address of its own
    // (Azure), and address is the one the person set, empty for the
    // service's own. takesVocabulary says whether it gets the Vocabulary.
    // checkSendsAudio says its check sends a moment of silence, having no
    // request that proves a key without transcribing.
    // check is its Test connection: {checked, checking, ok, status, failure,
    // httpStatus}, for the address and key it has now; status is core's
    // verdict, failure why a check that sent a request failed (unreachable,
    // keyRefused or serviceError, else empty) and httpStatus the status the
    // service answered with, 0 for none.
    Q_PROPERTY(QVariantList cloudServices READ cloudServices NOTIFY changed)
    // By provider id, for those with one: {bars: [{measure, value}], ratedModel}.
    // measure is accuracy, quality or speed, value out of 10 or null.
    Q_PROPERTY(QVariantMap speechRatings READ speechRatings NOTIFY changed)
    Q_PROPERTY(QVariantMap refinementRatings READ refinementRatings NOTIFY changed)
    // Core's sentence when the chosen speech service can't listen for the
    // Spoken Language, else empty.
    Q_PROPERTY(QString spokenLanguageProblem READ spokenLanguageProblem NOTIFY changed)

    // The probe has answered; until then nothing is suggested, fits or is
    // estimated.
    Q_PROPERTY(bool hardwareKnown READ hardwareKnown NOTIFY changed)
    // {chip, threads, memoryBytes, gpuMemoryBytes, gpu, gpuBackend}, the
    // graphics card being the first the probe found; empty until it answers.
    Q_PROPERTY(QVariantMap computer READ computer NOTIFY changed)
    // Where a job can run, { id, label, available }: the CPU, and each
    // graphics card with each backend that reaches it.
    Q_PROPERTY(QVariantList runPlaces READ runPlaces NOTIFY changed)
    // [{id, label, available}]: Automatic, the CPU and the backends a card
    // here reaches, and a saved one no card reaches, as unavailable.
    Q_PROPERTY(QVariantList accelerationOptions READ accelerationOptions NOTIFY changed)
    // [{id, label}] the chosen acceleration can run on; label is empty for a
    // saved card that has gone away.
    Q_PROPERTY(QVariantList graphicsCards READ graphicsCards NOTIFY changed)
    // Where the loaded Local Model runs, "NVIDIA GeForce RTX 3060 (CUDA)";
    // empty while none is loaded.
    Q_PROPERTY(QString runningOn READ runningOn NOTIFY changed)
    Q_PROPERTY(QString modelFolder READ modelFolder NOTIFY changed)
    Q_PROPERTY(double modelFolderBytes READ modelFolderBytes NOTIFY changed)

    // The Local Model catalog in its order, each {id, name, rating, bestFor,
    // sizeBytes, fit, werClear, werEveryday, streams, languages,
    // detectsLanguage, licence, fileName, estimatedSeconds, measuredSeconds,
    // bars, pros, cons, problem}. rating is recommended, good, situational
    // or notRecommended; fit fits, tight, tooLarge, or empty until the
    // hardware is known; the word errors are percentages; the seconds are
    // for 10 s of speech, null where there is no figure; problem is the
    // last download's or Speed Test's failure.
    Q_PROPERTY(QVariantList catalog READ catalog NOTIFY changed)
    // Model ids with a finished download, in catalog order.
    Q_PROPERTY(QStringList downloaded READ downloaded NOTIFY changed)
    // What tells the people on a call apart, { id, name, sizeBytes, problem (why
    // the last download failed, or empty) }, in downloaded and downloads like any
    // other; empty in a build without local speech.
    Q_PROPERTY(QVariantList speakerModels READ speakerModels NOTIFY downloadsChanged)
    // Quick cleanup's download, empty in a build without it. The id is used
    // in downloads, download(), cancel() and remove(). deleteBlock says
    // why the download must stay, or is empty when it can be deleted.
    Q_PROPERTY(QVariantMap quickCleanup READ quickCleanup NOTIFY changed)
    // Model id to the fraction downloaded, for each download running,
    // Quick cleanup's included.
    Q_PROPERTY(QVariantMap downloads READ downloads NOTIFY downloadsChanged)
    // Model ids whose Speed Test runs or waits its turn.
    Q_PROPERTY(QStringList speedTests READ speedTests NOTIFY changed)
    // The model the Local Model service runs: the chosen one, else the
    // suggestion for this computer.
    Q_PROPERTY(QString localModelChoice READ localModelChoice NOTIFY changed)
    // The suggestion for this computer and Spoken Language, once the
    // hardware is known; empty before.
    Q_PROPERTY(QString suggestedModel READ suggestedModel NOTIFY changed)
    // The model dictation uses: empty while another service is chosen or the
    // chosen model isn't downloaded.
    Q_PROPERTY(QString inUse READ inUse NOTIFY changed)

    // Each server's connection check, for the server the settings
    // name now: {checked, checking, ok, noModelList, status, models}. status
    // is core's verdict; checked is false before the first check of that
    // server. noModelList: the server answered but lists no models, so the
    // person types one; ok, as the server is usable, but not connected with
    // a list.
    Q_PROPERTY(QVariantMap speechEndpoint READ speechEndpoint NOTIFY changed)
    Q_PROPERTY(QVariantMap refinementEndpoint READ refinementEndpoint NOTIFY changed)

    // The OpenAI and Anthropic models refinement suggests, [{id, label}],
    // the default first.
    Q_PROPERTY(QVariantList geminiModels READ geminiModels NOTIFY geminiModelsChanged)
    Q_PROPERTY(QVariantList geminiSpeechModels READ geminiSpeechModels NOTIFY geminiModelsChanged)
    // Whether the Gemini sign-in has Antigravity's own transcription, which
    // needs a Google login.
    Q_PROPERTY(bool geminiTranscribes READ geminiTranscribes NOTIFY geminiModelsChanged)
    Q_PROPERTY(QVariantList openAiModels READ openAiModels CONSTANT)
    Q_PROPERTY(QVariantList anthropicModels READ anthropicModels CONSTANT)
    // Ollama, LM Studio and llama-server: [{id, label, running, models}],
    // label carrying the version of one found running.
    Q_PROPERTY(QVariantList runners READ runners NOTIFY changed)
    Q_PROPERTY(bool detectingRunners READ detectingRunners NOTIFY changed)
    // A look for runners has finished, so one not running really isn't.
    Q_PROPERTY(bool runnersChecked READ runnersChecked NOTIFY changed)
    // The cleanup model suggested for this computer, {tag, name, sizeBytes},
    // or empty where cleanup here would be slower than a cloud provider.
    Q_PROPERTY(QVariantMap cleanupSuggestion READ cleanupSuggestion NOTIFY changed)
    // Ollama is the runner and lacks the suggested cleanup model.
    Q_PROPERTY(bool offerPull READ offerPull NOTIFY changed)
    // The Ollama pull: {tag, completedBytes, totalBytes, running, error}.
    Q_PROPERTY(QVariantMap pull READ pull NOTIFY pullChanged)
    // The rules refinement follows unless a custom prompt replaces them.
    Q_PROPERTY(QString builtInSystemPrompt READ builtInSystemPrompt CONSTANT)

public:
    // Reads the settings as settings shows them (QuickSettings::shown), so
    // setup's draft shows in the services' states, as in System's.
    QuickModels(ApplicationController *controller, QuickSettings *settings, QObject *parent = nullptr);

    QVariantList speechServices() const { return m_speechServices; }
    QVariantList refinementProviders() const { return m_refinementProviders; }
    QVariantList cloudServices() const { return m_cloudServices; }
    QVariantMap speechRatings() const { return m_speechRatings; }
    QVariantMap refinementRatings() const { return m_refinementRatings; }
    QString spokenLanguageProblem() const { return m_spokenLanguageProblem; }
    bool hardwareKnown() const { return m_hardwareKnown; }
    QVariantMap computer() const { return m_computer; }
    QVariantList runPlaces() const { return m_runPlaces; }
    QVariantList accelerationOptions() const { return m_accelerationOptions; }
    QVariantList graphicsCards() const { return m_graphicsCards; }
    QString runningOn() const { return m_runningOn; }
    QString modelFolder() const { return m_modelFolder; }
    double modelFolderBytes() const { return m_modelFolderBytes; }
    QVariantList catalog() const { return m_catalog; }
    QStringList downloaded() const { return m_downloaded; }
    QVariantList speakerModels() const;
    QVariantMap quickCleanup() const { return m_quickCleanup; }
    QVariantMap downloads() const { return m_downloads; }
    QStringList speedTests() const { return m_speedTests; }
    QString localModelChoice() const { return m_localModelChoice; }
    QString suggestedModel() const { return m_suggestedModel; }
    QString inUse() const { return m_inUse; }
    QVariantMap speechEndpoint() const { return m_speechEndpoint; }
    QVariantMap refinementEndpoint() const { return m_refinementEndpoint; }
    QVariantList geminiModels() const;
    QVariantList geminiSpeechModels() const;
    bool geminiTranscribes() const;
    QVariantList openAiModels() const;
    QVariantList anthropicModels() const;
    QVariantList runners() const { return m_runners; }
    bool detectingRunners() const { return m_detectingRunners; }
    bool runnersChecked() const { return m_runnersChecked; }
    QVariantMap cleanupSuggestion() const { return m_cleanupSuggestion; }
    bool offerPull() const { return m_offerPull; }
    QVariantMap pull() const;
    QString builtInSystemPrompt() const;

    // Probes the hardware the first time: what a page that shows fits,
    // suggestions or ratings asks for when it opens. Probing loads the speech
    // engine's backends, so the daemon waits for a window to want it. A page
    // that shows the Local Runners looks for them with detectRunners().
    Q_INVOKABLE void checkComputer();
    // Asks the speech services that sign in whether they are signed in, for
    // setup and the pages that choose a service, where each is otherwise
    // unknown until the first dictation; their state follows the answers.
    Q_INVOKABLE void checkSignIns();
    // {id, label} of a speech service, the id as its label for one this
    // build lacks. Labels never change, so bindings may call it.
    Q_INVOKABLE QVariantMap service(const QString &id) const;
    // Whether an OpenAI model has an Ultrafast tier.
    Q_INVOKABLE bool supportsUltrafast(const QString &model) const;
    Q_INVOKABLE bool isAstraModel(const QString &model) const;

    // The Local Model catalog's operations, by model id, and Quick
    // cleanup's download by its id. A download keeps going with the window
    // closed and resumes at the next start; deleting the model dictation
    // uses moves it to another downloaded one.
    Q_INVOKABLE void download(const QString &id);
    Q_INVOKABLE void cancel(const QString &id);
    Q_INVOKABLE bool remove(const QString &id);
    Q_INVOKABLE void testSpeed(const QString &id);
    Q_INVOKABLE void openModelFolder();

    // Checks the server the settings name now.
    Q_INVOKABLE void testSpeechEndpoint();
    Q_INVOKABLE void testRefinementEndpoint();
    // Checks the cloud service with the key and address shown now; its
    // check in cloudServices follows. A key saved or an address changed
    // later shows no verdict until the next check.
    Q_INVOKABLE void testCloudService(const QString &id);
    // Takes a service the person added away: clears its key and address and
    // takes it out of the speech order, which, left empty, goes back to the
    // default one. Its entry keeps its model for when it comes back.
    // Returns false and changes nothing while the keyring hasn't answered
    // for the keys, as the key would stay; Accounts.cloudKeyErrors[id] then
    // says why.
    Q_INVOKABLE bool removeCloudService(const QString &id);
    Q_INVOKABLE void detectRunners();
    // Pulls the suggested cleanup model into Ollama, which becomes the
    // runner's model once it is there.
    Q_INVOKABLE void pullCleanupModel();
    Q_INVOKABLE void cancelPull();

signals:
    void changed();
    void geminiModelsChanged();
    void downloadsChanged();
    void pullChanged();

private:
    void refresh();
    void refreshDownloads();

    ApplicationController *m_controller;
    QuickSettings *m_settings;
    QVariantList m_speechServices;
    QVariantList m_refinementProviders;
    QVariantList m_cloudServices;
    QVariantMap m_speechRatings;
    QVariantMap m_refinementRatings;
    QString m_spokenLanguageProblem;
    bool m_hardwareKnown = false;
    QVariantMap m_computer;
    QVariantList m_runPlaces;
    QVariantList m_accelerationOptions;
    QVariantList m_graphicsCards;
    QString m_runningOn;
    QString m_modelFolder;
    double m_modelFolderBytes = 0;
    QVariantList m_catalog;
    QStringList m_downloaded;
    QVariantMap m_quickCleanup;
    QVariantMap m_downloads;
    QStringList m_speedTests;
    QString m_localModelChoice;
    QString m_suggestedModel;
    QString m_inUse;
    QVariantMap m_speechEndpoint;
    QVariantMap m_refinementEndpoint;
    QVariantList m_runners;
    bool m_detectingRunners = false;
    bool m_runnersChecked = false;
    QVariantMap m_cleanupSuggestion;
    bool m_offerPull = false;
};

} // namespace speecher
