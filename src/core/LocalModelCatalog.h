#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace speecher {

// How a model compares with the rest of the catalog, shown as a badge next to
// its name. Separate from the Hardware Tier's suggestion for this computer.
enum class ModelRating {
    Recommended,
    Good,
    // Worth it only for the case bestFor names.
    Situational,
    // Kept for people who already downloaded it; another model beats it.
    NotRecommended,
};

// One Local Model Speecher offers. The numbers come from transcribe.cpp
// v0.6.0's catalog/<variant>.json and the pinned Hugging Face revision; see
// LocalModelCatalog.cpp.
struct LocalModel {
    QString id;
    QString name;
    QString huggingFaceRepo{}; // empty with a downloadUrl
    QString revision{};
    QString fileName;
    QString sha256;
    QString downloadUrl{}; // empty: the Hugging Face file from the fields above
    qint64 sizeBytes = 0;
    double librispeechCleanWer = 0;
    double fleursEnglishWer = 0;
    // Artificial Analysis's AA-WER v2 for the model; 0 where it doesn't list
    // it. The Accuracy rating reads it.
    double artificialAnalysisWer = 0;
    bool streams = false;
    // transcribe.cpp's catalog/<variant>.json: the language codes the model
    // takes as a hint, and whether it detects the language when given none.
    // One that detects among only its own few isn't offered with Automatic,
    // though a meeting may run it (SpeechSettings::detectAmongItsOwn).
    QStringList languages{};
    bool detectsLanguage = false;
    bool detectsAmongItsOwn = false;
    // Languages it takes but is never suggested for, because another model
    // that takes them makes far fewer mistakes.
    QStringList notSuggestedFor{};
    QString licence;
    // Multiples of real time on transcribe.cpp's reference machines; 0 where
    // it published none.
    double m4MaxMetalSpeed = 0;
    double ryzen4750uVulkanSpeed = 0;
    // The file Speecher downloaded for this model before fileName, still used
    // where it is.
    struct EarlierFile {
        QString fileName;
        qint64 sizeBytes = 0;
    };
    std::optional<EarlierFile> earlierFile{};
    ModelRating rating = ModelRating::Good;
    // Who should pick it, in one short line: "Fewest mistakes if you can wait".
    QString bestFor{};
    QStringList pros{};
    QStringList cons{};
};

// "en fr de" as a list of language codes.
QStringList languageCodes(const char *spaceSeparated);

const QList<LocalModel> &localModelCatalog();
const LocalModel *findLocalModel(const QString &id);
// The model that tells a recording's speakers apart. It writes no text, so it
// is in no list of speech models and findLocalModel() doesn't know it.
const LocalModel &diarizationModel();
// The model that tells voices apart from one recording to the next.
const LocalModel &voiceModel();
// The model that reads lips, for Silent Dictations. It hears nothing, so it is
// in no list of speech models either.
const LocalModel &lipReadingModel();
#ifdef Q_OS_MACOS
// Whether this Mac has a Neural Engine that Core ML runs models on.
bool hasNeuralEngine();
// diarizationModel()'s weights for the Neural Engine, which needs that file too.
const LocalModel &neuralEngineModel();
#endif
// What this Speecher downloads to know who speaks in a recording: the first,
// and the others where they are built in and this computer runs them.
const QList<const LocalModel *> &speakerModels();
// Either kind by its id.
const LocalModel *findDownload(const QString &id);

// What the Hardware Tier needs to know about a machine. Memory is in bytes.
struct HardwareProfile {
    enum class Accelerator {
        Cpu,
        IntegratedGpu,
        DedicatedGpu,
        AppleSilicon,
    };
    Accelerator accelerator = Accelerator::Cpu;
    // The processor's brand string, e.g. "Apple M4 Max".
    QString chipName;
    quint64 systemRamBytes = 0;
    quint64 availableRamBytes = 0;
    // Dedicated GPU memory, or the Metal working set on Apple Silicon.
    quint64 gpuMemoryBytes = 0;
};

// What a model takes once loaded, about a third more than its file.
quint64 localModelMemoryBytes(qint64 fileBytes);
quint64 memoryBudgetBytes(const HardwareProfile &hardware);

enum class ModelFit {
    Fits,
    Tight,
    TooLarge,
};

ModelFit modelFit(const LocalModel &model, const HardwareProfile &hardware);

struct SpeedEstimate {
    double secondsFor10sSpeech = 0;
    // False when the machine is not the one the catalog measured on.
    bool measuredOnThisChip = false;
};

// Before a download: scaled from the nearest reference machine, Apple to the
// M4 Max, anything else to the Ryzen 4750U. Empty when the catalog has no
// figure for that machine.
std::optional<SpeedEstimate> estimatedSpeed(const LocalModel &model, const HardwareProfile &hardware);

// The model takes the Spoken Language as a hint, or detects it for Automatic.
bool localModelListensFor(const LocalModel &model, const QString &spokenLanguage);
// The hint transcribe.cpp wants for the Spoken Language, given the codes the
// loaded model declares. Speecher stores Filipino as "tl" and Norwegian as
// "no", as the speech services and Whisper do; Qwen3-ASR declares "fil", and
// Nemotron locales, among them "nb-NO".
QString localModelLanguageHint(const QString &spokenLanguage, const QStringList &declared);

// The model the setup assistant and Local models page put first: one that
// listens for the Spoken Language, when any does.
const LocalModel &suggestedLocalModel(const HardwareProfile &hardware, const QString &spokenLanguage);

// The Local Models a meeting runs with unless others are chosen: a quick one,
// Parakeet wherever it takes the Spoken Language,
// that writes as people talk, and one with fewer mistakes for the pass over the
// whole call afterwards, empty where none takes the Spoken Language.
QString defaultMeetingModel(const QString &spokenLanguage);
QString defaultSecondPassModel(const QString &spokenLanguage);

// "731 MB", "2.4 GB": decimal units, as download sizes are quoted.
QString downloadSizeText(qint64 bytes);

} // namespace speecher
