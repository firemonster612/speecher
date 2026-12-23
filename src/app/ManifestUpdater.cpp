#include "app/ManifestUpdater.h"

#include "core/SecretStore.h"
#include "core/SettingsStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>

#include <monocypher-ed25519.h>

#include <utility>

namespace speecher {
namespace {

constexpr int initialRetryIntervalMs = 5 * 60 * 1000;
constexpr int maximumRetryIntervalMs = 60 * 60 * 1000;
constexpr int visibleAutomaticFailureCount = 3;
// update-manifest.json, unsigned, stays published for installs from before
// manifests were signed.
const QUrl stableManifestUrl(QStringLiteral(
    "https://github.com/firemonster612/speecher/releases/latest/download/update-manifest.signed"));
const QUrl nightlyManifestUrl(QStringLiteral(
    "https://github.com/firemonster612/speecher/releases/download/nightly/update-manifest.signed"));
// Every manifest signature covers this first, so a manifest signature and a
// Sparkle signature made with the same key never stand in for each other.
// scripts/sign-update-manifest.py signs with the same prefix.
constexpr QByteArrayView manifestSignaturePrefix("Speecher update manifest v1\n");

void setError(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
}

int automaticRetryInterval(int failureCount)
{
    int interval = initialRetryIntervalMs;
    for (int failure = 1;
         failure < failureCount && interval < maximumRetryIntervalMs;
         ++failure) {
        interval = qMin(interval * 2, maximumRetryIntervalMs);
    }
    return interval;
}

} // namespace

ManifestUpdater::ManifestUpdater(SettingsStore *settings,
                                 QString platformKey,
                                 QString downloadKey,
                                 QString downloadDescription,
                                 QObject *parent)
    : UpdateController(parent)
    , m_settings(settings)
    , m_network(new QNetworkAccessManager(this))
    , m_checkTimer(new QTimer(this))
    , m_platformKey(std::move(platformKey))
    , m_downloadKey(std::move(downloadKey))
    , m_downloadDescription(std::move(downloadDescription))
    , m_checkChannel(updateSettings().channel)
    , m_selectedChannel(m_checkChannel)
{
    m_network->setTransferTimeout(30000);
    m_checkTimer->setSingleShot(true);
    m_dismissedVersion = m_settings->updatesDismissedVersion();

    connect(m_settings,
            &SettingsStore::updateSettingsChanged,
            this,
            &ManifestUpdater::updateSettingsChanged);
}

ManifestUpdater::~ManifestUpdater()
{
    clearDownload();
}

void ManifestUpdater::start()
{
    if (manifestPublicKey().size() != 32) {
        qWarning("Updates: this build has no update signing key "
                 "(SPEECHER_SPARKLE_ED_PUBLIC_KEY), so every update check will fail.");
    }
    connect(m_checkTimer, &QTimer::timeout, this, [this] {
        // A failed automatic check is retried on its backoff, due or not.
        const UpdateSettings updates = updateSettings();
        if (updates.autoCheck && (m_automaticCheckFailures > 0 || automaticCheckDue())) {
            beginCheck(updates.channel, true);
        }
        scheduleAutomaticCheck();
    });
    scheduleAutomaticCheck();

    QTimer::singleShot(0, this, [this] {
        const UpdateSettings updates = updateSettings();
        if (updates.autoCheck && automaticCheckDue()) {
            beginCheck(updates.channel, true);
        }
    });
}

bool ManifestUpdater::automaticCheckDue() const
{
    return speecher::automaticCheckDue(m_settings->updatesLastCheckTime(),
                                       updateSettings().checkIntervalMinutes,
                                       QDateTime::currentMSecsSinceEpoch());
}

void ManifestUpdater::scheduleAutomaticCheck()
{
    // Turning automatic checks back on emits updateSettingsChanged, which
    // arms the timer again, retry or not.
    const UpdateSettings updates = updateSettings();
    if (!updates.autoCheck) {
        m_checkTimer->stop();
        return;
    }
    const int intervalMinutes = updates.checkIntervalMinutes;
    // Backoff never retries slower than the interval itself.
    m_checkTimer->start(m_automaticCheckFailures > 0
                            ? int(qMin<qint64>(automaticRetryInterval(m_automaticCheckFailures),
                                               intervalMinutes * 60'000LL))
                            : automaticCheckDelayMs(m_settings->updatesLastCheckTime(),
                                                    intervalMinutes,
                                                    QDateTime::currentMSecsSinceEpoch()));
}

UpdateController::State ManifestUpdater::state() const
{
    return m_state;
}

QString ManifestUpdater::currentVersion() const
{
    return QStringLiteral(SPEECHER_VERSION);
}

qint64 ManifestUpdater::currentBuildNumber() const
{
    return SPEECHER_BUILD_NUMBER;
}

QString ManifestUpdater::availableVersion() const
{
    return m_manifest.version;
}

QString ManifestUpdater::availableVersionDisplay() const
{
    return m_manifest.channel == UpdateChannel::Nightly
        ? nightlyVersionDisplay(m_manifest.version,
                                m_manifest.buildNumber > 0 ? m_manifest.buildNumber : -1)
        : m_manifest.version;
}

int ManifestUpdater::downloadPercent() const
{
    return m_downloadPercent;
}

QString ManifestUpdater::errorMessage() const
{
    return m_error;
}

bool ManifestUpdater::bannerVisible() const
{
    if (m_state == State::Error) {
        return true;
    }
    if (m_state == State::UpdateAvailable) {
        return m_manifest.version != m_dismissedVersion;
    }
    return m_state == State::Downloading || m_state == State::ReadyToRestart
        || m_state == State::RestartPending || m_state == State::Restarting;
}

bool ManifestUpdater::repeatedAutomaticCheckFailure() const
{
    return m_automaticCheckFailures >= visibleAutomaticFailureCount;
}

bool ManifestUpdater::manualInstallRequired() const
{
    return m_manualInstallRequired;
}

bool ManifestUpdater::stableReplacementAvailable() const
{
    // Only an explicit switch to the Stable channel reads as "replaces this
    // Nightly Build" and waits for consent before downloading. The Nightly
    // channel surfacing a stable that happens to be the newest build is an
    // ordinary offer: it names the stable version and auto-installs normally.
    return m_manifest.channel == UpdateChannel::Stable
        && m_checkChannel == UpdateChannel::Stable
        && currentVersion().contains(QStringLiteral("-nightly"));
}

std::optional<QByteArray> ManifestUpdater::verifiedManifest(const QByteArray &signedManifest,
                                                            const QByteArray &publicKey,
                                                            QString *error)
{
    if (publicKey.size() != 32) {
        setError(error,
                 QStringLiteral("This build has no update signing key, so it cannot tell a "
                                "genuine update from a forged one. Download updates from the "
                                "releases page."));
        return std::nullopt;
    }
    const qsizetype newline = signedManifest.indexOf('\n');
    const auto signature = QByteArray::fromBase64Encoding(
        signedManifest.first(qMax<qsizetype>(newline, 0)),
        QByteArray::AbortOnBase64DecodingErrors);
    if (newline < 0 || !signature || signature.decoded.size() != 64) {
        setError(error, QStringLiteral("The update manifest is not signed."));
        return std::nullopt;
    }
    QByteArray manifest = signedManifest.sliced(newline + 1);
    const QByteArray message = manifestSignaturePrefix.toByteArray() + manifest;
    if (crypto_ed25519_check(reinterpret_cast<const uint8_t *>(signature.decoded.constData()),
                             reinterpret_cast<const uint8_t *>(publicKey.constData()),
                             reinterpret_cast<const uint8_t *>(message.constData()),
                             size_t(message.size()))
        != 0) {
        setError(error, QStringLiteral("The update manifest's signature does not match "
                                       "Speecher's release key."));
        return std::nullopt;
    }
    return manifest;
}

std::optional<UpdateManifest> ManifestUpdater::parseManifest(
    const QByteArray &json,
    const QString &platformKey,
    const QString &downloadKey,
    QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        setError(error, QStringLiteral("The update manifest is not valid JSON."));
        return std::nullopt;
    }

    const QJsonObject root = document.object();
    const QJsonObject platform = root.value(platformKey).toObject();
    UpdateManifest manifest;
    manifest.version = root.value(QStringLiteral("version")).toString();
    manifest.buildNumber = root.value(QStringLiteral("buildNumber")).toInteger(-1);
    manifest.downloadUrl = QUrl(platform.value(downloadKey).toString());
    manifest.sha256 = platform.value(QStringLiteral("sha256")).toString().toLatin1().toLower();

    const QRegularExpression shaPattern(QStringLiteral("^[0-9a-f]{64}$"));
    // A release version, such as 0.1.1-nightly.20260901+gabc1234. The
    // Windows updater names the downloaded installer after it, so it must
    // never carry a path separator.
    const QRegularExpression versionPattern(
        QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.-]+)?(\\+[0-9A-Za-z.-]+)?$"));
    if (!versionPattern.match(manifest.version).hasMatch() || manifest.buildNumber < 0
        || !manifest.downloadUrl.isValid()
        || manifest.downloadUrl.scheme() != QStringLiteral("https")
        || !shaPattern.match(QString::fromLatin1(manifest.sha256)).hasMatch()) {
        setError(error, QStringLiteral("The update manifest is missing required release data."));
        return std::nullopt;
    }
    return manifest;
}

bool ManifestUpdater::isNewerBuild(const UpdateManifest &manifest,
                                   qint64 currentBuildNumber)
{
    return manifest.buildNumber > currentBuildNumber;
}

bool ManifestUpdater::verifyDownload(const QString &path,
                                     const QByteArray &expectedSha,
                                     const QString &description,
                                     QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("Could not read the downloaded %1.").arg(description));
        return false;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file) || hash.result().toHex() != expectedSha) {
        setError(error,
                 QStringLiteral("The downloaded %1 did not match its SHA-256 checksum.")
                     .arg(description));
        return false;
    }
    return true;
}

bool ManifestUpdater::shouldOfferManifest(const UpdateManifest &manifest,
                                          qint64 currentBuildNumber,
                                          const QString &currentVersion,
                                          UpdateChannel channel,
                                          bool automaticCheck)
{
    if (isNewerBuild(manifest, currentBuildNumber)) {
        return true;
    }
    if (automaticCheck || manifest.channel != UpdateChannel::Stable
        || !currentVersion.contains(QStringLiteral("-nightly"))) {
        return false;
    }
    // A manual check lets a nightly install cross to the Stable Release: an
    // explicit switch to the Stable channel accepts even a downgrade, while
    // the Nightly channel only crosses to a stable at least as new as the
    // build already running.
    return channel == UpdateChannel::Stable
        || manifest.buildNumber >= currentBuildNumber;
}

std::optional<UpdateManifest> ManifestUpdater::bestCandidate(
    std::optional<UpdateManifest> primary,
    std::optional<UpdateManifest> stable)
{
    if (!primary) {
        return stable;
    }
    if (!stable) {
        return primary;
    }
    return stable->buildNumber >= primary->buildNumber ? stable : primary;
}

void ManifestUpdater::checkForUpdates(UpdateChannel channel)
{
    beginCheck(channel, false);
}

void ManifestUpdater::beginCheck(UpdateChannel channel, bool automaticCheck)
{
    if (m_state == State::Checking || m_state == State::Downloading
        || m_state == State::ReadyToRestart || m_state == State::RestartPending
        || m_state == State::Restarting) {
        return;
    }

    m_manifest = {};
    m_manualInstallRequired = false;
    m_restartWhenReady = false;
    m_checkChannel = channel;
    m_automaticCheck = automaticCheck;
    m_primaryCandidate.reset();
    m_primaryCheckError.clear();
    m_fetchingStable = false;
    setState(State::Checking);
    QNetworkRequest request(manifestUrl(channel));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_network->get(request);
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply] {
        finishCheck(reply);
    });
}

void ManifestUpdater::updateNow()
{
    if (m_state == State::ReadyToRestart) {
        restartNow();
        return;
    }
    if (m_state == State::Error || m_state == State::CheckFailed) {
        if (m_manualInstallRequired) {
            emit openReleasePageRequested();
            return;
        }
        checkForUpdates(updateSettings().channel);
        return;
    }
    if (m_state != State::UpdateAvailable) {
        return;
    }
    if (!supportsAutomaticDownloads()) {
        emit openReleasePageRequested();
        return;
    }
    beginDownload(true);
}

void ManifestUpdater::installAndRestart()
{
    // Only arm the automatic restart when an update is actually in hand;
    // in error states this button retries the check, and a leftover flag
    // would turn a later background download into a surprise restart.
    if (m_state == State::UpdateAvailable || m_state == State::Downloading
        || m_state == State::ReadyToRestart) {
        m_restartWhenReady = true;
    }
    updateNow();
}

void ManifestUpdater::restartNow()
{
    if (m_state != State::ReadyToRestart) {
        return;
    }
    // Captured at the moment of the restart request: a restart deferred to the
    // end of a dictation or recording still restores what the user was doing
    // when they asked.
    m_pendingReopenMainWindow = reopenMainWindow();
    if (busy()) {
        setState(State::RestartPending);
        return;
    }
    finishRestart();
}

void ManifestUpdater::finishRestart()
{
    if (m_pendingReopenMainWindow) {
        m_settings->setUpdatesReopenMainWindow(true);
    }
    restartApplication();
}

void ManifestUpdater::cancelDownload()
{
    if (m_state != State::Downloading) {
        return;
    }
    stopTransfer();
    setState(State::UpdateAvailable);
}

void ManifestUpdater::dismissAvailableVersion()
{
    // A failure's Dismiss acknowledges it.
    if (m_state == State::Error || m_state == State::CheckFailed) {
        m_manualInstallRequired = false;
        setState(State::Idle);
        return;
    }
    if (m_state != State::UpdateAvailable || m_manifest.version.isEmpty()) {
        return;
    }
    m_dismissedVersion = m_manifest.version;
    m_settings->setUpdatesDismissedVersion(m_dismissedVersion);
    emit changed();
}

const UpdateManifest &ManifestUpdater::manifest() const
{
    return m_manifest;
}

QUrl ManifestUpdater::manifestUrl(UpdateChannel channel) const
{
    return channel == UpdateChannel::Nightly ? nightlyManifestUrl : stableManifestUrl;
}

QByteArray ManifestUpdater::manifestPublicKey() const
{
    return QByteArray::fromBase64(QByteArrayLiteral(SPEECHER_UPDATE_PUBLIC_KEY));
}

void ManifestUpdater::finishCheck(QNetworkReply *reply)
{
    if (m_reply != reply) {
        return;
    }
    m_reply = nullptr;
    const QByteArray body = reply->readAll();
    const QString networkError = reply->error() == QNetworkReply::NoError
        ? QString()
        : reply->errorString();
    reply->deleteLater();

    QString error;
    std::optional<UpdateManifest> parsed;
    if (networkError.isEmpty()) {
        // Nothing in the manifest is read before its signature checks out.
        if (const auto manifest = verifiedManifest(body, manifestPublicKey(), &error)) {
            parsed = parseManifest(*manifest, m_platformKey, m_downloadKey, &error);
        }
    }
    if (parsed) {
        parsed->channel = m_fetchingStable ? UpdateChannel::Stable : m_checkChannel;
    }

    if (m_fetchingStable) {
        // The stable manifest is the Nightly check's extra look, so its
        // failure is not the check's failure: a nightly verdict already in
        // hand stands on its own, and a stable one can stand in for a nightly
        // feed that is down — the very release a broken feed must not hide.
        decideCheck(bestCandidate(m_primaryCandidate, parsed));
        return;
    }

    const QString checkError = networkError.isEmpty()
        ? error
        : QStringLiteral("Could not check for updates: %1").arg(networkError);

    // The Nightly channel also reads the stable manifest: the newest release
    // is sometimes a Stable Release, and a nightly install should get it too.
    if (m_checkChannel == UpdateChannel::Nightly) {
        m_primaryCandidate = parsed;
        m_primaryCheckError = parsed ? QString() : checkError;
        m_fetchingStable = true;
        QNetworkRequest request(manifestUrl(UpdateChannel::Stable));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        m_reply = m_network->get(request);
        connect(m_reply, &QNetworkReply::finished, this, [this, stableReply = m_reply] {
            finishCheck(stableReply);
        });
        return;
    }

    if (!parsed) {
        recordAutomaticCheckFailure();
        setState(State::CheckFailed, checkError);
        return;
    }

    decideCheck(parsed);
}

void ManifestUpdater::decideCheck(const std::optional<UpdateManifest> &candidate)
{
    const QString primaryError = m_primaryCheckError;
    m_primaryCandidate.reset();
    m_primaryCheckError.clear();
    m_fetchingStable = false;
    if (!candidate
        || !shouldOfferManifest(*candidate,
                                currentBuildNumber(),
                                currentVersion(),
                                m_checkChannel,
                                m_automaticCheck)) {
        m_manifest = {};
        // A check whose own feed failed only counts as a check when the other
        // leg produced an offer; "up to date" must not paper over a dead feed.
        if (!primaryError.isEmpty()) {
            recordAutomaticCheckFailure();
            setState(State::CheckFailed, primaryError);
            return;
        }
        m_settings->setUpdatesLastCheckTime(QDateTime::currentMSecsSinceEpoch());
        m_automaticCheckFailures = 0;
        scheduleAutomaticCheck();
        setState(State::UpToDate);
        return;
    }
    m_settings->setUpdatesLastCheckTime(QDateTime::currentMSecsSinceEpoch());
    m_automaticCheckFailures = 0;
    scheduleAutomaticCheck();

    m_manifest = *candidate;
    setState(State::UpdateAvailable);
    if (updateSettings().autoInstall
        && supportsAutomaticDownloads()
        && !stableReplacementAvailable()) {
        beginDownload(false);
    }
}

void ManifestUpdater::recordAutomaticCheckFailure()
{
    if (!m_automaticCheck) {
        return;
    }
    ++m_automaticCheckFailures;
    scheduleAutomaticCheck();
}

UpdateSettings ManifestUpdater::updateSettings() const
{
    return m_settings->dictationSnapshot().updates;
}

void ManifestUpdater::updateSettingsChanged()
{
    // A pending retry keeps its backoff through other setting changes; turning
    // automatic checks off stops it, and turning them on again starts one.
    const bool retryPending = m_automaticCheckFailures > 0 && m_checkTimer->isActive();
    if (!retryPending || !updateSettings().autoCheck) {
        scheduleAutomaticCheck();
    }
    const UpdateChannel channel = updateSettings().channel;
    if (channel == m_selectedChannel) {
        return;
    }
    m_selectedChannel = channel;
    if (m_state == State::ReadyToRestart || m_state == State::RestartPending
        || m_state == State::Restarting) {
        return;
    }

    stopTransfer();
    m_manifest = {};
    m_primaryCandidate.reset();
    m_primaryCheckError.clear();
    m_fetchingStable = false;
    m_manualInstallRequired = false;
    setState(State::Idle);
}

// Ends the check or download under way, with nothing left of the file.
void ManifestUpdater::stopTransfer()
{
    if (QNetworkReply *reply = std::exchange(m_reply, nullptr)) {
        QObject::disconnect(reply, nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    clearDownload();
    m_downloadError.clear();
    m_downloadPercent = 0;
    m_restartWhenReady = false;
}

void ManifestUpdater::beginDownload(bool openReleaseOnManualFailure)
{
    QString error;
    bool manualInstallRequired = false;
    m_download = createDownload(&error, &manualInstallRequired);
    if (!m_download) {
        m_manualInstallRequired = manualInstallRequired;
        setState(State::Error, error);
        if (openReleaseOnManualFailure && manualInstallRequired) {
            emit openReleasePageRequested();
        }
        return;
    }

    m_downloadPercent = 0;
    m_downloadError.clear();
    setState(State::Downloading);
    QNetworkRequest request(m_manifest.downloadUrl);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    m_reply = m_network->get(request);
    connect(m_reply, &QNetworkReply::readyRead, this, &ManifestUpdater::writeDownloadedData);
    connect(m_reply, &QNetworkReply::downloadProgress, this,
            [this](qint64 received, qint64 total) {
                if (total <= 0) {
                    return;
                }
                const int percent = int(received * 100 / total);
                if (percent != m_downloadPercent) {
                    m_downloadPercent = percent;
                    emit changed();
                }
            });
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply] {
        finishDownload(reply);
    });
}

void ManifestUpdater::writeDownloadedData()
{
    if (!m_reply || !m_download || !m_downloadError.isEmpty()) {
        return;
    }
    const QByteArray data = m_reply->readAll();
    if (m_download->write(data) != data.size()) {
        m_downloadError = QStringLiteral("Could not write the %1 update file.")
                              .arg(m_downloadDescription);
        m_reply->abort();
    }
}

void ManifestUpdater::finishDownload(QNetworkReply *reply)
{
    if (m_reply != reply) {
        return;
    }
    writeDownloadedData();
    m_reply = nullptr;
    const QString networkError = reply->error() == QNetworkReply::NoError
        ? QString()
        : reply->errorString();
    reply->deleteLater();
    if (!m_downloadError.isEmpty() || !networkError.isEmpty()) {
        const QString error = m_downloadError.isEmpty()
            ? QStringLiteral("Could not download the %1: %2")
                  .arg(m_downloadDescription, networkError)
            : m_downloadError;
        clearDownload();
        setState(State::Error, error);
        return;
    }

    m_download->flush();
    m_download->close();
    const QString downloadedPath = m_download->fileName();
    m_download.reset();

    QString error;
    if (!verifyDownload(downloadedPath,
                        m_manifest.sha256,
                        m_downloadDescription,
                        &error)
        || !installDownload(downloadedPath, &error)) {
        QFile::remove(downloadedPath);
        setState(State::Error, error);
        return;
    }
    m_downloadPercent = 100;
    setState(State::ReadyToRestart);
    if (m_restartWhenReady) {
        m_restartWhenReady = false;
        restartNow();
    }
}

void ManifestUpdater::clearDownload()
{
    if (!m_download) {
        return;
    }
    const QString path = m_download->fileName();
    m_download->close();
    m_download.reset();
    if (!path.isEmpty()) {
        QFile::remove(path);
    }
}

void ManifestUpdater::setState(State state, const QString &error)
{
    if (state == State::Error || state == State::CheckFailed) {
        m_restartWhenReady = false;
    }
    m_state = state;
    m_error = error;
    emit changed();
}

void ManifestUpdater::quitAfterKeySaves()
{
    m_settings->secrets()->afterWrites(&QCoreApplication::quit);
}

} // namespace speecher
