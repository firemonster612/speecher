#pragma once

#include <QObject>
#include <QString>

#include <functional>

namespace speecher {

enum class UpdateChannel;

// The banner's words for a nightly version string such as
// "0.2.1-nightly.20260921+gabc1234": the build number and commit are what
// actually change between nightlies. Without a build number the date stands in.
inline QString nightlyVersionDisplay(const QString &version, qint64 buildNumber = -1)
{
    const QString commit = version.section(QLatin1Char('+'), 1, 1);
    QString display;
    if (buildNumber >= 0) {
        display = QStringLiteral("nightly build %1").arg(buildNumber);
    } else {
        const QString date = version.section(QStringLiteral("-nightly."), 1, 1)
                                 .section(QLatin1Char('+'), 0, 0);
        display = date.isEmpty() ? QStringLiteral("nightly")
                                 : QStringLiteral("nightly %1").arg(date);
    }
    if (!commit.isEmpty()) {
        display += QStringLiteral(" (%1)").arg(commit);
    }
    return display;
}

// Whether intervalMinutes have passed since the last automatic check. A last
// check in the future means the clock was set back, and waiting for it to come
// round again could take days.
inline bool automaticCheckDue(qint64 lastCheckMs, int intervalMinutes, qint64 nowMs)
{
    return nowMs < lastCheckMs || nowMs - lastCheckMs >= intervalMinutes * 60'000LL;
}

// How long to wait before asking again whether an automatic check is due:
// until it is, but never under a minute, so a due check that cannot start yet
// is retried rather than spun on, and never over an hour, so a week-long
// interval follows the wall clock across sleep and stays in QTimer's range.
inline int automaticCheckDelayMs(qint64 lastCheckMs, int intervalMinutes, qint64 nowMs)
{
    constexpr qint64 minuteMs = 60'000;
    if (automaticCheckDue(lastCheckMs, intervalMinutes, nowMs)) {
        return int(minuteMs);
    }
    return int(qBound(minuteMs, lastCheckMs + intervalMinutes * minuteMs - nowMs, 60 * minuteMs));
}

class UpdateController : public QObject {
    Q_OBJECT

public:
    enum class State {
        Idle,
        Checking,
        CheckFailed,
        UpToDate,
        UpdateAvailable,
        Downloading,
        ReadyToRestart,
        RestartPending,
        Restarting,
        Error,
    };
    Q_ENUM(State)

    using QObject::QObject;
    ~UpdateController() override = default;

    virtual void start() = 0;
    virtual State state() const = 0;
    virtual QString currentVersion() const = 0;
    virtual QString availableVersion() const = 0;
    // What an update banner calls the offered version. A stable release is its
    // number; a nightly names its build and commit, because its bare version
    // number repeats across builds and reads as "the same update again".
    virtual QString availableVersionDisplay() const { return availableVersion(); }
    virtual int downloadPercent() const = 0;
    virtual QString errorMessage() const = 0;
    virtual bool isAppImage() const = 0;
    virtual bool supportsAutomaticDownloads() const = 0;
    virtual bool bannerVisible() const = 0;
    virtual bool repeatedAutomaticCheckFailure() const = 0;
    virtual bool manualInstallRequired() const = 0;
    virtual bool stableReplacementAvailable() const = 0;

    // Asked, when a restart is asked for, whether the main window is on
    // screen, so the relaunched app reopens it.
    void setReopenMainWindowProvider(std::function<bool()> provider)
    {
        m_reopenMainWindowProvider = std::move(provider);
    }

    // What a restart now would cut short or lose: UnsavedTranscripts are a
    // finished batch's transcripts that are only on screen. A restart asked
    // for meanwhile waits in RestartPending until resumePendingRestart() finds
    // nothing in the way.
    enum class RestartBlocker { None, Dictation, Recording, FileTranscription, UnsavedTranscripts };

    void setRestartBlockerProvider(std::function<RestartBlocker()> provider)
    {
        m_restartBlockerProvider = std::move(provider);
    }

    RestartBlocker restartBlocker() const
    {
        return m_restartBlockerProvider ? m_restartBlockerProvider() : RestartBlocker::None;
    }

public slots:
    // Called whenever restartBlocker()'s answer may have changed.
    void resumePendingRestart()
    {
        if (state() == State::RestartPending && !busy()) {
            finishRestart();
        }
    }
    virtual void checkForUpdates(UpdateChannel channel) = 0;
    virtual void updateNow() = 0;
    // One click through the whole tail of the flow: download if needed,
    // install, then restart without waiting for another prompt.
    virtual void installAndRestart() = 0;
    // Stops a download; the update can be downloaded again.
    virtual void cancelDownload() = 0;
    virtual void dismissAvailableVersion() = 0;

signals:
    void changed();
    void openReleasePageRequested();

protected:
    bool reopenMainWindow() const
    {
        return m_reopenMainWindowProvider && m_reopenMainWindowProvider();
    }

    bool busy() const
    {
        return restartBlocker() != RestartBlocker::None;
    }

    // Restarts into the installed update, restoring what the user was doing
    // when the restart was asked for.
    virtual void finishRestart() = 0;

private:
    std::function<bool()> m_reopenMainWindowProvider;
    std::function<RestartBlocker()> m_restartBlockerProvider;
};

} // namespace speecher
