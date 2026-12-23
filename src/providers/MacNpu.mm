#include "providers/Npu.h"

#include "core/LocalModelCatalog.h"
#include "npu/DiarizerNetwork.h"
#include "npu/Gguf.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <transcribe/nemotron3_diar.h>

#include <Accelerate/Accelerate.h>
#import <CoreML/CoreML.h>

#include <algorithm>
#include <mutex>
#include <vector>

namespace {

// The Core ML model takes a fixed number of rows, of which the first few are
// real: 684 at most after a call, 541 during one.
constexpr int kRows = 685;

} // namespace

struct SpeecherNpuDiarizer {
    MLModel *model;
    // The first layer, which the Core ML model leaves out.
    std::vector<float> melIn;
};

namespace speecher {
namespace {

using namespace npu;

QString errorText(NSError *error)
{
    return QString::fromNSString(error.localizedDescription);
}

// The Core ML model is a folder. Its weights are downloaded into it, and the
// program carries the rest.
QString modelFolder(const QFileInfo &weights)
{
    const QDir folder(QDir::cleanPath(weights.path() + QStringLiteral("/..")));
    folder.mkpath(QStringLiteral("analytics"));
    for (const char *name : {"analytics/coremldata.bin", "coremldata.bin", "metadata.json", "model.mil"}) {
        const QString file = QString::fromLatin1(name);
        // Leaves a file that is there.
        QFile::copy(QStringLiteral(":/neuralengine/") + file, folder.filePath(file));
    }
    return folder.path();
}

// Core ML quietly gives the CPU what the Neural Engine can't take, so the log
// says how much that is. It takes seconds to find out.
void logPlacement(NSURL *model, MLModelConfiguration *configuration)
{
    [MLComputePlan loadContentsOfURL:model configuration:configuration completionHandler:^(MLComputePlan *plan, NSError *error) {
        if (!plan) {
            qWarning().noquote() << "where Core ML runs the diarization model isn't known:" << errorText(error);
            return;
        }
        int placed = 0;
        int onNeuralEngine = 0;
        for (MLModelStructureProgramOperation *operation in plan.modelStructure.program.functions[@"main"].block.operations) {
            // Constants run nowhere.
            if (MLComputePlanDeviceUsage *usage = [plan computeDeviceUsageForMLProgramOperation:operation]) {
                ++placed;
                onNeuralEngine += [usage.preferredComputeDevice isKindOfClass:MLNeuralEngineComputeDevice.class];
            }
        }
        qInfo("telling speakers apart: Core ML plans %d of %d operations for the Neural Engine", onNeuralEngine, placed);
    }];
}

MLMultiArray *multiArray(void *data, NSArray<NSNumber *> *shape, NSArray<NSNumber *> *strides, MLMultiArrayDataType type)
{
    return [[MLMultiArray alloc] initWithDataPointer:data shape:shape dataType:type strides:strides deallocator:nil error:nil];
}

// A transcribe_nemotron3_diar_step.
bool runStep(void *context, const float *mel, int added, const float *previous, int earlier, float *embeddings,
             float *probabilities)
{
    const auto *self = static_cast<const SpeecherNpuDiarizer *>(context);
    const int rows = earlier + added;
    if (rows > kRows) {
        qWarning("telling speakers apart left the NPU: a step of %d rows", rows);
        return false;
    }
    cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, added, kWidth, kStackedMel, 1, mel, kStackedMel,
                self->melIn.data(), kStackedMel, 0, embeddings, kWidth);
    // Core ML's buffers for each step would otherwise pile up.
    @autoreleasepool {
        std::vector<float> packed(size_t(kRows) * kWidth);
        std::copy_n(embeddings, size_t(added) * kWidth,
                    std::copy_n(previous, size_t(earlier) * kWidth, packed.begin()));
        int32_t length = rows;
        NSError *error = nil;
        MLDictionaryFeatureProvider *input = [[MLDictionaryFeatureProvider alloc]
            initWithDictionary:@{
                @"packed_embeddings" : multiArray(packed.data(), @[ @1, @(kRows), @(kWidth) ], @[ @(kRows * kWidth), @(kWidth), @1 ],
                                                  MLMultiArrayDataTypeFloat32),
                @"packed_length" : multiArray(&length, @[ @1 ], @[ @1 ], MLMultiArrayDataTypeInt32),
            }
                         error:&error];
        const id<MLFeatureProvider> output = input ? [self->model predictionFromFeatures:input error:&error] : nil;
        if (!output) {
            qWarning().noquote() << "telling speakers apart left the NPU:" << errorText(error);
            return false;
        }
        MLMultiArray *likely = [output featureValueForName:@"native_probabilities"].multiArrayValue;
        const NSInteger nextFrame = likely.strides[1].integerValue;
        const NSInteger nextSpeaker = likely.strides[2].integerValue;
        [likely getBytesWithHandler:^(const void *bytes, NSInteger) {
            const auto *values = static_cast<const float *>(bytes);
            for (int frame = 0; frame < rows * kUpsampling; ++frame) {
                for (int speaker = 0; speaker < kSpeakers; ++speaker) {
                    probabilities[frame * kSpeakers + speaker] = values[frame * nextFrame + speaker * nextSpeaker];
                }
            }
        }];
    }
    return true;
}

} // namespace

bool hasNpu()
{
    return hasNeuralEngine();
}

LocalSpeechEngine::Device npuDevice()
{
    return {{}, QStringLiteral("Apple Neural Engine"), QStringLiteral("npu"), LocalSpeechEngine::Device::Type::Accelerator};
}

int npuCopies()
{
    return 0;
}

void registerNpu() {}

NpuDiarizer::~NpuDiarizer()
{
    delete m_diarizer;
}

bool NpuDiarizer::load(const QString &modelPath, QString *error)
{
    const auto failed = [error](const QString &why) {
        *error = QStringLiteral("The NPU can't tell speakers apart: %1.").arg(why);
        return false;
    };
    const QFileInfo coreMlWeights(QFileInfo(modelPath).dir().filePath(neuralEngineModel().fileName));
    if (!coreMlWeights.exists()) {
        return failed(QStringLiteral("its model for the Neural Engine isn't downloaded"));
    }
    MLModelConfiguration *configuration = [[MLModelConfiguration alloc] init];
    configuration.computeUnits = MLComputeUnitsCPUAndNeuralEngine;
    NSURL *folder = [NSURL fileURLWithPath:modelFolder(coreMlWeights).toNSString()];
    NSError *problem = nil;
    MLModel *model = [MLModel modelWithContentsOfURL:folder configuration:configuration error:&problem];
    if (!model) {
        return failed(errorText(problem));
    }
    try {
        Gguf weights(modelPath.toStdString());
        m_diarizer = new SpeecherNpuDiarizer{model, weights.tensor("enc.pre_encode.proj.weight", kStackedMel * kWidth)};
    } catch (const std::exception &failure) {
        return failed(QString::fromUtf8(failure.what()));
    }
    static std::once_flag logged;
    std::call_once(logged, logPlacement, folder, configuration);
    return true;
}

void NpuDiarizer::attachTo(transcribe_diarize_session *session) const
{
    transcribe_nemotron3_diar_set_step(session, runStep, m_diarizer);
}

} // namespace speecher
