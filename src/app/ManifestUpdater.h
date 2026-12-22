#pragma once

#include "app/UpdateController.h"
#include "core/AppSettings.h"

#include <QUrl>

#include <memory>
#include <optional>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace speecher {

class ManifestUpdaterTestAccess;
class SettingsStore;

struct UpdateManifest {
    QString version;
    qint64 buildNumber = 0;
    QUrl downloadUrl;
    QByteArray sha256;
    UpdateChannel channel = UpdateChannel::Stable;
};

class ManifestUpdater : public UpdateController {
    Q_OBJECT

public:
    ManifestUpdater(SettingsStore *settings,
                    QString platformKey,
                    QString downloadKey,
                    QString downloadDescription,
                    QObject *parent = nullptr);
    ~ManifestUpdater() override;

    void start() override;
    State state() const override;
    QString currentVersion() const override;
    qint64 currentBuildNumber() const;
    QString availableVersion() const override;
    QString availableVersionDisplay() const override;
    int downloadPercent() const override;
    QString errorMessage() const override;
    bool bannerVisible() const override;
    bool repeatedAutomaticCheckFailure() const override;
    bool manualInstallRequired() const override;
    bool stableReplacementAvailable() const override;

    // The manifest bytes a signed manifest carries, once its Ed25519
    // signature checks out against publicKey (32 raw bytes). A signed
    // manifest is the base64 signature, a newline, then the manifest bytes;
    // the signature covers manifestSignaturePrefix followed by those bytes.
    static std::optional<QByteArray> verifiedManifest(const QByteArray &signedManifest,
                                                       const QByteArray &publicKey,
                                                       QString *error = nullptr);
    static std::optional<UpdateManifest> parseManifest(
        const QByteArray &json,
        const QString &platformKey,
        const QString &downloadKey,
        QString *error = nullptr);
    static bool isNewerBuild(const UpdateManifest &manifest, qint64 currentBuildNumber);
    static bool verifyDownload(const QString &path,
                               const QByteArray &expectedSha,
                               const QString &description,
                               QString *error = nullptr);

public slots:
    void checkForUpdates(UpdateChannel channel) override;
    void updateNow() override;
    void installAndRestart() override;
    void cancelDownload() override;
    void dismissAvailableVersion() override;

protected:
    const UpdateManifest &manifest() const;
    void setState(State state, const QString &error = {});

    virtual std::unique_ptr<QFile> createDownload(QString *error,
                                                   bool *manualInstallRequired) = 0;
    virtual bool installDownload(const QString &path, QString *error) = 0;
    virtual void restartApplication() = 0;
    // Quits once the key saves still under way settle, as
    // ApplicationController::quitApplication does, so a restart keeps them.
    void quitAfterKeySaves();
    void finishRestart() override;
    // Where a check fetches the channel's signed manifest.
    virtual QUrl manifestUrl(UpdateChannel channel) const;
    // The key manifests must be signed with: the one compiled in, or empty
    // in a build configured without SPEECHER_SPARKLE_ED_PUBLIC_KEY.
    virtual QByteArray manifestPublicKey() const;

private:
    friend class ManifestUpdaterTestAccess;

    static bool shouldOfferManifest(const UpdateManifest &manifest,
                                    qint64 currentBuildNumber,
                                    const QString &currentVersion,
                                    UpdateChannel channel,
                                    bool automaticCheck);
    // Which of a check's fetched manifests to offer: the newest build wins,
    // and a tie goes to the Stable Release, whose artifact the nightly built
    // from the same commit duplicates.
    static std::optional<UpdateManifest> bestCandidate(
        std::optional<UpdateManifest> primary,
        std::optional<UpdateManifest> stable);
    void beginCheck(UpdateChannel channel, bool automaticCheck);
    void decideCheck(const std::optional<UpdateManifest> &candidate);
    // The saved update settings, read without waiting for the keyring.
    UpdateSettings updateSettings() const;
    void updateSettingsChanged();
    bool automaticCheckDue() const;
    // Arms the timer for the next automatic check, or the retry of a failed one.
    void scheduleAutomaticCheck();
    void finishCheck(QNetworkReply *reply);
    void recordAutomaticCheckFailure();
    void beginDownload(bool openReleaseOnManualFailure);
    void writeDownloadedData();
    void finishDownload(QNetworkReply *reply);
    void clearDownload();
    void stopTransfer();
    void restartNow();

    SettingsStore *m_settings;
    QNetworkAccessManager *m_network;
    QTimer *m_checkTimer;
    QNetworkReply *m_reply = nullptr;
    std::unique_ptr<QFile> m_download;
    UpdateManifest m_manifest;
    QString m_platformKey;
    QString m_downloadKey;
    QString m_downloadDescription;
    QString m_downloadError;
    QString m_dismissedVersion;
    bool m_pendingReopenMainWindow = false;
    // The Nightly channel's check reads both manifests, so a stable release
    // that is the newest build reaches nightly installs too. The nightly
    // manifest lands first and waits here while the stable one is fetched; a
    // failed nightly leg leaves its error here so the stable leg can still
    // offer, and only a check with nothing to offer reports the failure.
    std::optional<UpdateManifest> m_primaryCandidate;
    QString m_primaryCheckError;
    bool m_fetchingStable = false;
    UpdateChannel m_checkChannel;
    UpdateChannel m_selectedChannel;
    bool m_automaticCheck = false;
    bool m_restartWhenReady = false;
    bool m_manualInstallRequired = false;
    int m_automaticCheckFailures = 0;
    State m_state = State::Idle;
    int m_downloadPercent = 0;
    QString m_error;
};

} // namespace speecher
