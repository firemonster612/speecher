#include "app/DictationInputs.h"

#include "app/PlatformComposition.h"
#include "core/LocalModelCatalog.h"
#include "lips/CameraInput.h"
#include "providers/LocalModelStore.h"

#include <utility>

namespace speecher {

DictationInputs::DictationInputs(const PlatformComposition &platform, const LocalModelStore &models, QObject *parent)
    : QObject(parent)
    , m_platform(platform)
    , m_models(models)
{
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    m_camera = new CameraInput([&models] { return models.modelPath(lipReadingModel()); }, this);
#endif
}

void DictationInputs::request(bool silent, QObject *context, Answer answer) const
{
    if (!silent) {
        m_platform.requestMicrophoneAccess(context, [answer = std::move(answer)](bool granted) {
            granted ? answer({}, {}) : answer(microphoneAccessOffText(), {ErrorFix::MicrophonePermission});
        });
        return;
    }
    if (!m_camera) {
        answer(QStringLiteral("This build of Speecher can't read lips."), {});
        return;
    }
    if (!m_models.isDownloaded(lipReadingModel())) {
        answer(QStringLiteral("Silent dictation needs its model. Download it in Models."), modelsPageFix());
        return;
    }
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    CameraInput::requestAccess(context, [answer = std::move(answer)](bool granted) {
        answer(granted ? QString()
                       : QStringLiteral("Camera access is off. Allow Speecher under Privacy & Security > Camera, then "
                                        "try again."),
               {});
    });
#endif
}

QString DictationInputs::microphoneAccessOffText()
{
    return QStringLiteral("Microphone access is off. Allow Speecher under Privacy & Security > "
                          "Microphone, then try again.");
}

} // namespace speecher
