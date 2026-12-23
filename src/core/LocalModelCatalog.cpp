#include "core/LocalModelCatalog.h"

#include "core/AppSettings.h"

#include <QHash>

#include <algorithm>

namespace speecher {
namespace {

constexpr quint64 gib = quint64(1) << 30;
constexpr double runtimeMemoryFactor = 1.35;
constexpr double maxSuggestedSecondsFor10s = 1.5;

// Q8_0 files unless noted. Revisions and sha256 are the Hugging Face commit and
// LFS object checked on 2026-09-25 or later; WER, speed and languages are from transcribe.cpp
// v0.6.0's catalog/<variant>.json (speed: xrt_compute on the 35 s dots
// sample). Granite Speech 5.0 470M TurboCTC is left out: its output has no
// punctuation or capitals. AA-WER is Artificial Analysis's speech-to-text
// leaderboard, read 2026-10-05, and 2026-10-30 for Parakeet v3.
const QList<LocalModel> catalog{
    {
        .id = QStringLiteral("moonshine-small"),
        .name = QStringLiteral("Moonshine Small"),
        .huggingFaceRepo = QStringLiteral("handy-computer/moonshine-streaming-small-gguf"),
        .revision = QStringLiteral("7e32b1b3dfce5d3a38dad59630ffce608f15c4aa"),
        .fileName = QStringLiteral("moonshine-streaming-small-Q8_0.gguf"),
        .sha256 = QStringLiteral("d03670f69629b649085d0f44a63d97668b4119117cc9611a4e4ad94341713dfc"),
        .sizeBytes = 198506848,
        .librispeechCleanWer = 2.54,
        .fleursEnglishWer = 8.55,
        .streams = true,
        .languages = languageCodes("en"),
        .licence = QStringLiteral("MIT"),
        .m4MaxMetalSpeed = 58.59,
        .ryzen4750uVulkanSpeed = 14.16,
        .rating = ModelRating::Good,
        .bestFor = QStringLiteral("Computers short on memory"),
        .pros = {QStringLiteral("Smallest download"),
                 QStringLiteral("Words appear as you speak")},
        .cons = {QStringLiteral("About twice the mistakes of Parakeet 0.6B on everyday speech")},
    },
    {
        .id = QStringLiteral("moonshine-medium"),
        .name = QStringLiteral("Moonshine Medium"),
        .huggingFaceRepo = QStringLiteral("handy-computer/moonshine-streaming-medium-gguf"),
        .revision = QStringLiteral("0f99e956a9e63d591ddd7f2a20dfead255e96c68"),
        .fileName = QStringLiteral("moonshine-streaming-medium-Q8_0.gguf"),
        .sha256 = QStringLiteral("f7c9564249b508f6012927ec4f9e536087da53a7047f858ca9975bea5f75299e"),
        .sizeBytes = 295793568,
        .librispeechCleanWer = 2.16,
        .fleursEnglishWer = 7.87,
        .streams = true,
        .languages = languageCodes("en"),
        .licence = QStringLiteral("MIT"),
        .m4MaxMetalSpeed = 36.12,
        .ryzen4750uVulkanSpeed = 8.9,
        .rating = ModelRating::Good,
        .bestFor = QStringLiteral("Computers short on memory"),
        .pros = {QStringLiteral("Words appear as you speak"),
                 QStringLiteral("Fewer mistakes than Moonshine Small")},
        .cons = {QStringLiteral("About twice the mistakes of Parakeet 0.6B on everyday speech")},
    },
    {
        // transcribe.cpp published no Apple speed for either Cohere Transcribe 2.
        .id = QStringLiteral("cohere-2-nano"),
        .name = QStringLiteral("Cohere Transcribe 2 Nano"),
        .huggingFaceRepo = QStringLiteral("handy-computer/cohere-transcribe-2.0-nano-gguf"),
        .revision = QStringLiteral("e964315c3683c5c767418452ccce0819f455ac11"),
        .fileName = QStringLiteral("cohere-transcribe-2.0-nano-Q8_0.gguf"),
        .sha256 = QStringLiteral("2afb16bce03e75f2c25aefc3dbc0eaba8734a98a6ddb3bba50147d6b6fcbcd89"),
        .sizeBytes = 527797280,
        .librispeechCleanWer = 1.59,
        .fleursEnglishWer = 4.05,
        .streams = false,
        .languages = languageCodes("en fr de it es pt el nl pl zh ja ko vi ar"),
        .detectsAmongItsOwn = true,
        .licence = QStringLiteral("Apache 2.0"),
        .m4MaxMetalSpeed = 0,
        .ryzen4750uVulkanSpeed = 30.18,
        .rating = ModelRating::Good,
        .bestFor = QStringLiteral("Its 14 languages without the wait"),
        .pros = {QStringLiteral("14 languages"),
                 QStringLiteral("Fewer mistakes than Parakeet v3 in every language both take"),
                 QStringLiteral("Quick even on older laptops")},
        .cons = {QStringLiteral("Text appears after you stop"),
                 QStringLiteral("A few more mistakes than Parakeet 0.6B in English"),
                 QStringLiteral("Twice the mistakes of Cohere Transcribe 2 when you mix languages")},
    },
    {
        .id = QStringLiteral("parakeet"),
        .name = QStringLiteral("Parakeet 0.6B"),
        .huggingFaceRepo = QStringLiteral("handy-computer/parakeet-unified-en-0.6b-gguf"),
        .revision = QStringLiteral("d5249700b2382bf5c5024c2421d101b8db54a629"),
        .fileName = QStringLiteral("parakeet-unified-en-0.6b-Q8_0.gguf"),
        .sha256 = QStringLiteral("4b50b6dd862bf6e346929aaf4f5eaacec003bfa3f56462d6c874b41ef2f38795"),
        .sizeBytes = 731357568,
        .librispeechCleanWer = 1.60,
        .fleursEnglishWer = 3.99,
        .streams = true,
        .languages = languageCodes("en"),
        // transcribe.cpp's catalog says CC-BY-4.0; the upstream model card wins.
        .licence = QStringLiteral("NVIDIA Open Model License"),
        .m4MaxMetalSpeed = 228.39,
        .ryzen4750uVulkanSpeed = 26.01,
        .rating = ModelRating::Recommended,
        .bestFor = QStringLiteral("Most people"),
        .pros = {QStringLiteral("Words appear as you speak"),
                 QStringLiteral("Fewest mistakes of the models that show words as you speak"),
                 QStringLiteral("Quick even on older laptops")},
        .cons = {QStringLiteral("More mistakes than Qwen3-ASR on everyday speech")},
    },
    {
        .id = QStringLiteral("parakeet-v3"),
        .name = QStringLiteral("Parakeet v3 0.6B"),
        .huggingFaceRepo = QStringLiteral("handy-computer/parakeet-tdt-0.6b-v3-gguf"),
        .revision = QStringLiteral("d8d8c32cb2017c57e5307767343e97870f8a7f53"),
        .fileName = QStringLiteral("parakeet-tdt-0.6b-v3-Q8_0.gguf"),
        .sha256 = QStringLiteral("5859f77944efcd8eafa23a6350731960b2b55b2203df51f319665c807d802cc7"),
        .sizeBytes = 739508576,
        .librispeechCleanWer = 1.94,
        .fleursEnglishWer = 4.83,
        .artificialAnalysisWer = 4.5,
        .streams = false,
        .languages = languageCodes("bg hr cs da nl en et fi fr de el hu it lv lt mt pl pt ro ru sk sl es sv uk"),
        .detectsAmongItsOwn = true,
        // Over 5 points of FLEURS WER behind Whisper Large v3 Turbo.
        .notSuggestedFor = languageCodes("el da fi sv"),
        .licence = QStringLiteral("CC BY 4.0"),
        .m4MaxMetalSpeed = 215.45,
        .ryzen4750uVulkanSpeed = 25.84,
        .rating = ModelRating::Situational,
        .bestFor = QStringLiteral("European languages without the wait"),
        .pros = {QStringLiteral("25 European languages"),
                 QStringLiteral("Quick even on older laptops")},
        .cons = {QStringLiteral("Text appears after you stop"),
                 QStringLiteral("More mistakes than Parakeet 0.6B in English"),
                 QStringLiteral("Many more mistakes than Whisper in Greek, Danish, Finnish and Swedish")},
    },
    {
        // Its languages are locales in transcribe.cpp's catalog; see
        // localModelLanguageHint.
        .id = QStringLiteral("nemotron"),
        .name = QStringLiteral("Nemotron 3.5 0.6B"),
        .huggingFaceRepo = QStringLiteral("handy-computer/nemotron-3.5-asr-streaming-0.6b-gguf"),
        .revision = QStringLiteral("53ce288f69326b415aeef030cfcb02a08a8096dd"),
        .fileName = QStringLiteral("nemotron-3.5-asr-streaming-0.6b-Q8_0.gguf"),
        .sha256 = QStringLiteral("b94545b313b3223fda7b2857a52681da813935c2127643d1e9ff0c23d988089c"),
        .sizeBytes = 751094240,
        .librispeechCleanWer = 3.05,
        .fleursEnglishWer = 7.90,
        .streams = true,
        .languages = languageCodes("en es fr it pt nl de tr ru ar hi ja ko vi uk pl sv cs no da bg fi hr sk zh hu "
                                   "ro et"),
        .detectsLanguage = true,
        // About twice the FLEURS errors, or more, of the best model that takes
        // the language: all but Hindi, and English, where Parakeet 0.6B wins.
        // Whisper has fewer in most, so Automatic stays with it too.
        .notSuggestedFor = languageCodes("auto es fr it pt nl de tr ru ar ja ko vi uk pl sv cs no da bg fi hr sk zh "
                                         "hu ro et"),
        .licence = QStringLiteral("OpenMDW 1.1"),
        .m4MaxMetalSpeed = 138.26,
        .ryzen4750uVulkanSpeed = 17.09,
        .rating = ModelRating::Situational,
        .bestFor = QStringLiteral("Words as you speak in languages other than English"),
        .pros = {QStringLiteral("Words appear as you speak, in 28 languages"),
                 QStringLiteral("Half the mistakes of Whisper in Hindi"),
                 QStringLiteral("Quick even on older laptops")},
        .cons = {QStringLiteral("About twice the mistakes of Whisper in most languages"),
                 QStringLiteral("About twice the mistakes of Parakeet 0.6B in English")},
    },
    {
        .id = QStringLiteral("whisper-turbo"),
        .name = QStringLiteral("Whisper Large v3 Turbo"),
        .huggingFaceRepo = QStringLiteral("handy-computer/whisper-large-v3-turbo-gguf"),
        .revision = QStringLiteral("ceea6c8a94a21ab85be244d311e874a39344dbf5"),
        .fileName = QStringLiteral("whisper-large-v3-turbo-Q8_0.gguf"),
        .sha256 = QStringLiteral("b2e30cc286bc9f3aba4db9099fc7403543497c05ce7100d0d83091ddfd25a183"),
        .sizeBytes = 886381760,
        .librispeechCleanWer = 2.01,
        .fleursEnglishWer = 4.38,
        .artificialAnalysisWer = 4.62,
        .streams = false,
        .languages = languageCodes("af am ar as az ba be bg bn bo br bs ca cs cy da de el en es et eu fa fi fo "
                                   "fr gl gu haw ha he hi hr ht hu hy id is it ja jw ka kk km kn ko la lb ln lo "
                                   "lt lv mg mi mk ml mn mr ms mt my ne nl nn no oc pa pl ps pt ro ru sa sd si "
                                   "sk sl sn so sq sr su sv sw ta te tg th tk tl tr tt uk ur uz vi yi yo yue zh"),
        .detectsLanguage = true,
        .licence = QStringLiteral("Apache 2.0"),
        .m4MaxMetalSpeed = 51.12,
        .ryzen4750uVulkanSpeed = 3.69,
        .rating = ModelRating::Situational,
        .bestFor = QStringLiteral("Few mistakes in under 1 GB, if you can wait"),
        .pros = {QStringLiteral("Fewer mistakes than the Moonshine models on everyday speech")},
        .cons = {QStringLiteral("Text appears after you stop"),
                 QStringLiteral("More mistakes than Parakeet 0.6B on everyday speech"),
                 QStringLiteral("Now and then leaves out punctuation"),
                 QStringLiteral("A few seconds' wait on older laptops")},
    },
    {
        // Hard-capped rather than chunked, at over an hour of audio.
        .id = QStringLiteral("qwen3-asr"),
        .name = QStringLiteral("Qwen3-ASR 1.7B"),
        .huggingFaceRepo = QStringLiteral("handy-computer/Qwen3-ASR-1.7B-gguf"),
        .revision = QStringLiteral("3555bd238a8572bbace3ebf60d23b036dc0a5dbe"),
        .fileName = QStringLiteral("Qwen3-ASR-1.7B-Q8_0.gguf"),
        .sha256 = QStringLiteral("9a0d81792dfea2d5f278b8a63deb3ea6e02139ce42c2301f32ea19c4f77526b7"),
        .sizeBytes = 2185030624,
        .librispeechCleanWer = 1.62,
        .fleursEnglishWer = 3.23,
        .streams = false,
        // transcribe.cpp declares Filipino as fil; see localModelLanguageHint.
        .languages = languageCodes("zh en yue ar de fr es pt id it ko ru th vi ja tr hi ms nl sv da fi pl cs "
                                   "tl fa el ro hu mk"),
        .detectsLanguage = true,
        .licence = QStringLiteral("Apache 2.0"),
        .m4MaxMetalSpeed = 36.83,
        .ryzen4750uVulkanSpeed = 3.72,
        .rating = ModelRating::Good,
        .bestFor = QStringLiteral("Fewest mistakes, if you can wait"),
        .pros = {QStringLiteral("Fewest mistakes on everyday speech")},
        .cons = {QStringLiteral("2.2 GB download"),
                 QStringLiteral("Text appears after you stop"),
                 QStringLiteral("A few seconds' wait on older laptops")},
    },
    {
        // Q4_K_M: clear-speech WER is 0.01 points off Q8_0's. FLEURS was
        // measured at Q8_0 only.
        .id = QStringLiteral("cohere-2"),
        .name = QStringLiteral("Cohere Transcribe 2"),
        .huggingFaceRepo = QStringLiteral("handy-computer/cohere-transcribe-2.0-gguf"),
        .revision = QStringLiteral("c5ee570b152bafdede71a08da15a10526d889209"),
        .fileName = QStringLiteral("cohere-transcribe-2.0-Q4_K_M.gguf"),
        .sha256 = QStringLiteral("27ce7f9d9a69bf00353e8d69a17a4a79f070fad993a3e836ab76514589da8890"),
        .sizeBytes = 1404711296,
        .librispeechCleanWer = 1.38,
        .fleursEnglishWer = 3.27,
        .streams = false,
        .languages = languageCodes("en fr de it es pt el nl pl zh ja ko vi ar"),
        .detectsAmongItsOwn = true,
        .licence = QStringLiteral("Apache 2.0"),
        .m4MaxMetalSpeed = 0,
        .ryzen4750uVulkanSpeed = 9.33,
        .earlierFile = LocalModel::EarlierFile{QStringLiteral("cohere-transcribe-2.0-Q8_0.gguf"), 2352361856},
        .rating = ModelRating::Good,
        .bestFor = QStringLiteral("Few mistakes in 14 languages, if you can wait"),
        .pros = {QStringLiteral("Fewest mistakes in 12 of its 14 languages"),
                 QStringLiteral("More than twice as quick as Qwen3-ASR")},
        .cons = {QStringLiteral("1.4 GB download"),
                 QStringLiteral("Text appears after you stop"),
                 QStringLiteral("About a second's wait on older laptops")},
    },
    {
        .id = QStringLiteral("cohere"),
        .name = QStringLiteral("Cohere Transcribe"),
        .huggingFaceRepo = QStringLiteral("handy-computer/cohere-transcribe-03-2026-gguf"),
        .revision = QStringLiteral("ab667acedcb5d8d56837ef3ed3568c3ad50dde47"),
        .fileName = QStringLiteral("cohere-transcribe-03-2026-Q8_0.gguf"),
        .sha256 = QStringLiteral("931916663432fd895423a4291a8400221802b288967ca2d435fc5e3141c9e71e"),
        .sizeBytes = 2410655232,
        .librispeechCleanWer = 1.27,
        .fleursEnglishWer = 5.08,
        .artificialAnalysisWer = 4.57,
        .streams = false,
        .languages = languageCodes("en fr de es it pt nl pl el ar ja zh vi ko"),
        .licence = QStringLiteral("Apache 2.0"),
        .m4MaxMetalSpeed = 75.14,
        .ryzen4750uVulkanSpeed = 8.52,
        .rating = ModelRating::Situational,
        .bestFor = QStringLiteral("Clear read-aloud speech, if you can wait"),
        .pros = {QStringLiteral("Fewest mistakes on clear speech")},
        .cons = {QStringLiteral("2.4 GB download"),
                 QStringLiteral("Text appears after you stop"),
                 QStringLiteral("More mistakes than Parakeet 0.6B on everyday speech")},
    },
    {
        // Q5_K_M: Q4_K_M loses half a point of WER and would be no better than
        // Cohere. Clear-speech WER is the Q5_K_M figure; FLEURS was measured
        // at Q8_0 only. Speed is the Q8_0 run, the nearest quant measured;
        // transcribe.cpp did not run it on the Ryzen 4750U.
        .id = QStringLiteral("voxtral-small"),
        .name = QStringLiteral("Voxtral Small 24B"),
        .huggingFaceRepo = QStringLiteral("handy-computer/Voxtral-Small-24B-2507-gguf"),
        .revision = QStringLiteral("4ab5a0708a16619b2b5b98f14b20333e0de17943"),
        .fileName = QStringLiteral("Voxtral-Small-24B-2507-Q5_K_M.gguf"),
        .sha256 = QStringLiteral("a53f73a5f63b7663fe155977616a636acac567dac898f6ef82ca519017e8b6e7"),
        .sizeBytes = 17138659808,
        .librispeechCleanWer = 1.60,
        .fleursEnglishWer = 3.55,
        .artificialAnalysisWer = 2.77,
        .streams = false,
        .languages = languageCodes("en fr de es it pt nl hi"),
        .detectsLanguage = true,
        .licence = QStringLiteral("Apache 2.0"),
        .m4MaxMetalSpeed = 2.41,
        .ryzen4750uVulkanSpeed = 0,
        .rating = ModelRating::NotRecommended,
        .bestFor = QStringLiteral("Not worth it: Qwen3-ASR does as well at an eighth of the size"),
        .pros = {QStringLiteral("Few mistakes on everyday speech")},
        .cons = {QStringLiteral("17 GB download"),
                 QStringLiteral("Text appears after you stop"),
                 QStringLiteral("Needs a 24 GB graphics card or a Mac with 32 GB or more"),
                 QStringLiteral("Slow: several seconds after you stop")},
    },
};

quint64 minusOrZero(quint64 value, quint64 subtract)
{
    return value > subtract ? value - subtract : 0;
}

// The first of ids that takes the Spoken Language and is any good at it.
QString firstListeningFor(const QString &spokenLanguage, const QStringList &ids)
{
    for (const QString &id : ids) {
        const LocalModel *model = findLocalModel(id);
        if (model && localModelListensFor(*model, spokenLanguage) && !model->notSuggestedFor.contains(spokenLanguage)) {
            return id;
        }
    }
    return {};
}

} // namespace

QStringList languageCodes(const char *spaceSeparated)
{
    return QString::fromLatin1(spaceSeparated).split(QLatin1Char(' '));
}

const QList<LocalModel> &localModelCatalog()
{
    return catalog;
}

const LocalModel *findLocalModel(const QString &id)
{
    const auto it = std::find_if(catalog.cbegin(), catalog.cend(),
                                 [&id](const LocalModel &model) { return model.id == id; });
    return it == catalog.cend() ? nullptr : &*it;
}

const LocalModel &diarizationModel()
{
    // Q8_0, whose diarization error rate on AMI is within 0.01 points of the
    // full-size file's, 9.22% to 9.21%.
    static const LocalModel model{
        .id = QStringLiteral("nemotron-diarization"),
        .name = QStringLiteral("Nemotron 3 Diarization"),
        .huggingFaceRepo = QStringLiteral("handy-computer/Nemotron-3-Diarization-gguf"),
        .revision = QStringLiteral("dfb4385f5adcd8a108821404b787dbf3835b4590"),
        .fileName = QStringLiteral("Nemotron-3-Diarization-Q8_0.gguf"),
        .sha256 = QStringLiteral("8bb6dbb3de10c94f2b413e83e0219f6a7c4a86e3a9be3074e2b46e17b9770028"),
        .sizeBytes = 108664384,
        .licence = QStringLiteral("OpenMDW 1.1"),
    };
    return model;
}

const LocalModel &voiceModel()
{
    // CAM++ trained on Chinese and English speakers, as sherpa-onnx exports it.
    static const LocalModel model{
        .id = QStringLiteral("campplus-voices"),
        .name = QStringLiteral("CAM++"),
        .fileName = QStringLiteral("campplus-voices.onnx"),
        .sha256 = QStringLiteral("53cab20ba8f2eb2f6e2d89ecc18e88ef3222169b61b4419cbc13666744a4574b"),
        // The release's own spelling.
        .downloadUrl = QStringLiteral("https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-recongition-models/"
                                      "3dspeaker_speech_campplus_sv_zh_en_16k-common_advanced.onnx"),
        .sizeBytes = 28281165,
        .licence = QStringLiteral("Apache 2.0"),
    };
    return model;
}

#ifdef Q_OS_MACOS
const LocalModel &neuralEngineModel()
{
    static const LocalModel model{
        .id = QStringLiteral("nemotron-diarization-neural-engine"),
        .name = QStringLiteral("Nemotron 3 Diarization for the Neural Engine"),
        .fileName = QStringLiteral("nemotron-diarization.mlmodelc/weights/weight.bin"),
        .sha256 = QStringLiteral("9479423361e71506bd5e36dcab7d267a3db2fc974face1a56e83e344a3312c0a"),
        // The same revision as in cmake/MacNpu.cmake.
        .downloadUrl = QStringLiteral("https://huggingface.co/smdesai/Nemotron-3-Diarization-CoreML/resolve/"
                                      "391be0a7229c907aa65ee1c78d3d4b794d067ac8/offline/models/"
                                      "encoder_head_fp16_bc1s.mlmodelc/weights/weight.bin"),
        .sizeBytes = 198564832,
        .licence = QStringLiteral("OpenMDW 1.1"),
    };
    return model;
}
#endif

const QList<const LocalModel *> &speakerModels()
{
    static const QList<const LocalModel *> models = [] {
        QList<const LocalModel *> list{&diarizationModel()};
#ifdef Q_OS_MACOS
        if (hasNeuralEngine()) {
            list.append(&neuralEngineModel());
        }
#endif
#ifdef SPEECHER_WITH_QUICK_CLEANUP
        list.append(&voiceModel());
#endif
        return list;
    }();
    return models;
}

const LocalModel &lipReadingModel()
{
    // Q8_0: as FLARE has it, that gets 14.4% of the words wrong in 68 phrases
    // of 9 people against 14.2% for F16. These weights were trained on for poor
    // light (docs/adr/0016-silent-dictation.md). It also has MediaPipe's face
    // detector and face mesh, which find the mouth. scripts/make-lip-model.py
    // makes the file.
    static const LocalModel model{
        .id = QStringLiteral("flare-large"),
        .name = QStringLiteral("FLARE Large"),
        .fileName = QStringLiteral("flare-large-lips-2-Q8_0.gguf"),
        .sha256 = QStringLiteral("8b78c28fc18db8a859f5e2f66c11b708a18f15c51f9ef118062a740d182f2af1"),
        .downloadUrl = QStringLiteral("https://github.com/firemonster612/speecher/releases/download/lip-reading-model-1/"
                                      "flare-large-lips-2-Q8_0.gguf"),
        .sizeBytes = 432853376,
        .languages = {QStringLiteral("en")},
        .licence = QStringLiteral("MIT and Apache 2.0"),
    };
    return model;
}

const LocalModel *findDownload(const QString &id)
{
    if (id == lipReadingModel().id) {
        return &lipReadingModel();
    }
    const auto it = std::ranges::find(speakerModels(), id, &LocalModel::id);
    return it == speakerModels().cend() ? findLocalModel(id) : *it;
}

quint64 localModelMemoryBytes(qint64 fileBytes)
{
    return quint64(double(fileBytes) * runtimeMemoryFactor);
}

quint64 memoryBudgetBytes(const HardwareProfile &hardware)
{
    switch (hardware.accelerator) {
    case HardwareProfile::Accelerator::DedicatedGpu:
        return minusOrZero(hardware.gpuMemoryBytes, gib);
    case HardwareProfile::Accelerator::AppleSilicon: {
        // What Jan observed macOS leaves an app: RAM less 10% and 2.5 GB.
        const quint64 usable =
            minusOrZero(quint64(double(hardware.systemRamBytes) * 0.9), quint64(2.5 * double(gib)));
        return std::min(hardware.gpuMemoryBytes, quint64(0.85 * double(usable)));
    }
    case HardwareProfile::Accelerator::IntegratedGpu:
    case HardwareProfile::Accelerator::Cpu:
        break;
    }
    // An integrated GPU's memory is system RAM, so it never adds to the budget.
    return minusOrZero(hardware.availableRamBytes, 2 * gib);
}

ModelFit modelFit(const LocalModel &model, const HardwareProfile &hardware)
{
    const quint64 need = localModelMemoryBytes(model.sizeBytes);
    const quint64 budget = memoryBudgetBytes(hardware);
    if (need <= budget / 2) {
        return ModelFit::Fits;
    }
    return need <= budget ? ModelFit::Tight : ModelFit::TooLarge;
}

std::optional<SpeedEstimate> estimatedSpeed(const LocalModel &model, const HardwareProfile &hardware)
{
    const bool apple = hardware.accelerator == HardwareProfile::Accelerator::AppleSilicon;
    const double multiple = apple ? model.m4MaxMetalSpeed : model.ryzen4750uVulkanSpeed;
    if (multiple <= 0) {
        return std::nullopt;
    }
    const QString referenceChip = apple ? QStringLiteral("M4 Max") : QStringLiteral("4750U");
    return SpeedEstimate{10.0 / multiple, hardware.chipName.contains(referenceChip)};
}

QString localModelLanguageHint(const QString &spokenLanguage, const QStringList &declared)
{
    static const QHash<QString, QString> otherCodes{{QStringLiteral("tl"), QStringLiteral("fil")},
                                                    {QStringLiteral("no"), QStringLiteral("nb")}};
    if (spokenLanguage.isEmpty() || declared.contains(spokenLanguage)) {
        return spokenLanguage;
    }
    for (const QString &code : {spokenLanguage, otherCodes.value(spokenLanguage, spokenLanguage)}) {
        for (const QString &tag : declared) {
            if (tag == code || tag.startsWith(code + QLatin1Char('-'))) {
                return tag;
            }
        }
    }
    return spokenLanguage;
}

bool localModelListensFor(const LocalModel &model, const QString &spokenLanguage)
{
    return spokenLanguage == QLatin1String(kAutomaticSpokenLanguage) ? model.detectsLanguage
                                                                   : model.languages.contains(spokenLanguage);
}

const LocalModel &suggestedLocalModel(const HardwareProfile &hardware, const QString &spokenLanguage)
{
    // Only the models that listen for the language, unless none does.
    QList<const LocalModel *> candidates;
    for (const LocalModel &model : catalog) {
        if (localModelListensFor(model, spokenLanguage) && !model.notSuggestedFor.contains(spokenLanguage)) {
            candidates << &model;
        }
    }
    if (candidates.isEmpty()) {
        for (const LocalModel &model : catalog) {
            candidates << &model;
        }
    }
    const auto quickStreamingFit = [&](const LocalModel &model) {
        if (!model.streams || modelFit(model, hardware) != ModelFit::Fits) {
            return false;
        }
        const std::optional<SpeedEstimate> speed = estimatedSpeed(model, hardware);
        return speed && speed->secondsFor10sSpeech <= maxSuggestedSecondsFor10s;
    };
    const LocalModel *best = nullptr;
    for (const LocalModel *model : std::as_const(candidates)) {
        if (quickStreamingFit(*model) && (!best || model->fleursEnglishWer < best->fleursEnglishWer)) {
            best = model;
        }
    }
    if (best) {
        return *best;
    }
    // Fit depends only on size, so the smallest model is also the smallest
    // that fits whenever any does.
    return **std::min_element(candidates.cbegin(), candidates.cend(),
                              [](const LocalModel *left, const LocalModel *right) {
                                  return left->sizeBytes < right->sizeBytes;
                              });
}

QString defaultMeetingModel(const QString &spokenLanguage)
{
    if (spokenLanguage == QStringLiteral("en")) {
        return QStringLiteral("parakeet");
    }
    const LocalModel &european = *findLocalModel(QStringLiteral("parakeet-v3"));
    if (spokenLanguage == QLatin1String(kAutomaticSpokenLanguage) || european.languages.contains(spokenLanguage)) {
        return european.id;
    }
    // Whisper takes every language, but is several times slower.
    const QString model = firstListeningFor(spokenLanguage, {QStringLiteral("nemotron")});
    return model.isEmpty() ? QStringLiteral("whisper-turbo") : model;
}

QString defaultSecondPassModel(const QString &spokenLanguage)
{
    const QString best = QStringLiteral("cohere-2");
    return spokenLanguage == QLatin1String(kAutomaticSpokenLanguage)
        ? best : firstListeningFor(spokenLanguage, {best, QStringLiteral("qwen3-asr")});
}

QString downloadSizeText(qint64 bytes)
{
    constexpr double megabyte = 1e6;
    constexpr double gigabyte = 1e9;
    if (bytes < qint64(gigabyte)) {
        return QStringLiteral("%1 MB").arg(qRound(double(bytes) / megabyte));
    }
    return QStringLiteral("%1 GB").arg(double(bytes) / gigabyte, 0, 'f', 1);
}

} // namespace speecher
