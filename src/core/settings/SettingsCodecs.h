#pragma once

#include "core/AppSettings.h"
#include "core/ShortcutBinding.h"
#include "core/settings/SettingsFile.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <optional>
#include <vector>

namespace speecher {

// The JSON array stored under key; empty when nothing or anything else is.
// The settings migrations read the JSON lists older releases stored with it.
inline QJsonArray storedArray(const QSettings &settings, const QString &key)
{
    return QJsonDocument::fromJson(settings.value(key).toByteArray()).array();
}

// The user's rules as refinement/rules stores them, and a profile's
// switches for rules as its "rules" object stores them.
QJsonArray refinementRulesJson(const QList<RefinementRule> &rules);
QJsonObject ruleSwitchesJson(const QMap<QString, bool> &switches);

// Where Claude Code keeps its sign-in: its config directory, which
// CLAUDE_CONFIG_DIR moves from ~/.claude.
QString defaultClaudeCredentialsPath();

class SettingsCodecs {
public:
    SettingsCodecs();

    bool launchAtLogin() const;
    LocalSpeechSettings localSpeechSettings() const; void setLocalSpeechSettings(const LocalSpeechSettings &value);
    // Without apiKey: SettingsStore keeps the key in the keyring.
    ServerSettings speechServer() const; void setSpeechServer(const ServerSettings &value);
    QMap<QString, QString> cloudSpeechAddresses() const; void setCloudSpeechAddresses(const QMap<QString, QString> &value);
    ServerSettings refinementServer() const; void setRefinementServer(const ServerSettings &value);
    LocalRunnerSettings localRunnerSettings() const; void setLocalRunnerSettings(const LocalRunnerSettings &value);
    QList<VocabularyEntry> vocabularyEntries() const; void setVocabularyEntries(const QList<VocabularyEntry> &entries);
    bool recordVocabularyUsage(const QString &text);
    // Saves each term the list holds no spelling of yet, ignoring case, as a
    // manual key term, and writes the settings out. Returns the ones it held already,
    // or nothing when the settings could not be written.
    static std::optional<QStringList> addVocabularyTerms(const QStringList &terms);
    AudioCaptureSettings audioCaptureSettings() const; void setAudioCaptureSettings(const AudioCaptureSettings &value);
    // An app or type naming a deleted profile reads and saves without it.
    AppsSettings apps() const; void setApps(const AppsSettings &value);
    ScreenLearningSettings screenLearning() const;
    void setScreenLearning(const ScreenLearningSettings &value);
    bool correctionLearningEnabled() const;
    HistorySettings historySettings() const; void setHistorySettings(const HistorySettings &value);
    RecordingSettings recordingSettings() const; void setRecordingSettings(const RecordingSettings &value);
    QList<RefinementRule> refinementRules() const; void setRefinementRules(const QList<RefinementRule> &value);
    // A profile's switch for a rule that no longer exists reads and saves
    // without it, so save the rules first.
    QList<WritingProfileSettings> writingProfileSettings() const; void setWritingProfileSettings(const QList<WritingProfileSettings> &value);
    QString cliproxyOauthDir() const;
    DeliverySteps deliverySteps() const; void setDeliverySteps(const DeliverySteps &value);
    void setYdotoolEnabled(bool value);
    // The binding Speecher keeps for a Global Shortcut, a combination or a
    // single key; empty when none is stored. Where a desktop shortcut service
    // keeps the combination (KGlobalAccel, the portal), only a single key and
    // the session shortcuts are stored here.
    ShortcutBinding globalShortcut(GlobalShortcutRole role) const; void setGlobalShortcut(GlobalShortcutRole role, const ShortcutBinding &value);
    // A Global Shortcut's combination binder and single-key binder share its
    // stored binding. Each forgets only a binding of its own kind, so one side
    // clearing just after the other side set a binding keeps that binding.
    void forgetGlobalShortcutCombination(GlobalShortcutRole role);
    void forgetGlobalShortcutSingleKey(GlobalShortcutRole role);
    // The person cleared the binding: one is stored, and it is empty. A
    // binder with a default binds the default only when nothing is stored.
    bool globalShortcutCleared(GlobalShortcutRole role) const;
    // The person let the portal's shortcut go. The portal hands an app's
    // shortcuts back whenever a session is restored, so until a new one is
    // bound, Speecher restores none.
    bool portalShortcutCleared(GlobalShortcutRole role) const; void setPortalShortcutCleared(GlobalShortcutRole role, bool value);
    // Whether an update restart left the main window to reopen, and when it
    // was set (0 when not).
    bool updatesReopenMainWindow() const; void setUpdatesReopenMainWindow(bool value);
    qint64 updatesReopenMainWindowTime() const;
    qint64 updatesLastCheckTime() const; void setUpdatesLastCheckTime(qint64 value);
    QString updatesDismissedVersion() const; void setUpdatesDismissedVersion(const QString &value);
    QString updatesLastRunVersion() const; void setUpdatesLastRunVersion(const QString &value);
    qint64 updatesLastRunBuildNumber() const; void setUpdatesLastRunBuildNumber(qint64 value);
    QString updatesPendingWhatsNewVersion() const; void setUpdatesPendingWhatsNewVersion(const QString &value);
    // Every field fields() reads, from the file. The keyring keys stay empty.
    AppSettings snapshot() const;
    // Saves every stored field of draft, and nothing else.
    void writeSnapshot(const AppSettings &draft);
    // The first field Speecher never stores whose value differs between the
    // two, by its path in AppSettings ("speech.vocabulary"); empty if none.
    static QString changedUnstoredField(const AppSettings &before, const AppSettings &after);

private:
    struct Field;
    // Every AppSettings field once (see SettingsFields.cpp).
    static const std::vector<Field> &fields();

    // The Vocabulary as last read, and the saved bytes it was read from. Every
    // snapshot holds it, and a long one takes longer to decode than all the rest.
    mutable QByteArray m_vocabularySaved;
    mutable QList<VocabularyEntry> m_vocabulary;

protected:
    SettingsFile m_settings;
};

} // namespace speecher
