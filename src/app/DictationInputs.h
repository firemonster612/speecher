#pragma once

#include "dictation/PopupPresentation.h"

#include <QObject>
#include <QString>

#include <functional>

namespace speecher {

class CameraInput;
class LocalModelStore;
class PlatformComposition;

// What a Dictation Session listens or sees with, and whether the system lets
// it: the microphone, or for a Silent Dictation the camera.
class DictationInputs : public QObject {
    Q_OBJECT

public:
    DictationInputs(const PlatformComposition &platform, const LocalModelStore &models, QObject *parent);

    // None where this build can't read lips.
    CameraInput *camera() const { return m_camera; }
    // Asks the system for one of them, where it wants to be asked. Answers with
    // why the dictation can't have it and what fixes that, or empty text, and
    // never once context is gone.
    using Answer = std::function<void(const QString &refusal, const PopupErrorAction &fix)>;
    void request(bool silent, QObject *context, Answer answer) const;

    static QString microphoneAccessOffText();

private:
    const PlatformComposition &m_platform;
    const LocalModelStore &m_models;
    CameraInput *m_camera = nullptr;
};

} // namespace speecher
