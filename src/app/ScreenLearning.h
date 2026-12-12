// Watches one delivered dictation and sends changed frames to the chosen vision model.
#pragma once

#include <QImage>
#include <QObject>
#include <QTimer>

#include "core/Target.h"
#include "app/LearningFrames.h"

namespace speecher {

class KWinWindowGuard;
class LearningCapture;
class ProviderRegistry;
class SettingsStore;
class TargetProvider;

class ScreenLearning final : public QObject {
    Q_OBJECT

public:
    ScreenLearning(SettingsStore &settings, ProviderRegistry &providers, TargetProvider &targets, QObject *parent);
    bool available() const;
    bool connected() const;
    bool watching() const;
    void connectSource(bool monitor);
    void disconnectSource();
    void observe(const Target &target, const QString &text, const QString &profile);
    void finish();
    void cancel();

signals:
    void changed();

private:
    void checkFocus();
    void reset();
    SettingsStore &m_settings;
    ProviderRegistry &m_providers;
    TargetProvider &m_targets;
    LearningCapture *m_capture;
#ifdef Q_OS_LINUX
    KWinWindowGuard *m_monitorGuard = nullptr;
#endif
    QObject *m_requests = nullptr;
    bool m_monitor = false;
    bool m_monitorArmed = false;
    bool m_checking = false;
    quint64 m_generation = 0;
    QTimer m_deadline;
    QTimer m_focus;
    Target m_target;
    QString m_pasted;
    QString m_profile;
    QImage m_pending;
    LearningFrames m_frames;
};

} // namespace speecher
