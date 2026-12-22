#pragma once

// A keyring in memory for SecretStore, and what a test of the keys it holds
// waits on or compares.

#include "test_secrets.h"
#include "test_settings_paths.h"

#include <QDirIterator>
#include <QFile>
#include <QMap>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>

#include <functional>

namespace speecher::test {

// The keyring every store in a suite asks (SecretStore::setKeyringBackend):
// entries in memory, answered in the order asked on the event loop's next
// turn, or by release() while held. A refused request fails as a locked or
// missing keyring does.
class FakeKeyring : public QObject {
public:
    using Request = SecretStore::KeyringRequest;

    QMap<QString, QString> entries;
    bool refuseReads = false;
    bool refuseWrites = false;
    bool refuseDeletes = false;
    // Holds every answer not yet given, as a keyring waiting on the person
    // does, until release() or hold goes.
    bool hold = false;
    int requests = 0;

    FakeKeyring()
    {
        SecretStore::setKeyringBackend([this](const QObject *context, Request request, const QString &entry,
                                              const QString &value, SecretStore::KeyringDone done) {
            ask(context, request, entry, value, std::move(done));
        });
    }
    ~FakeKeyring() override { SecretStore::setKeyringBackend({}); }

    void release()
    {
        hold = false;
        while (!m_answers.isEmpty()) m_answers.takeFirst()();
    }

private:
    void ask(const QObject *context, Request request, const QString &entry, const QString &value,
             SecretStore::KeyringDone done)
    {
        ++requests;
        const bool refused = request == Request::Read ? refuseReads
            : request == Request::Write              ? refuseWrites
                                                     : refuseDeletes;
        m_answers.append([this, context = QPointer<const QObject>(context), request, entry, value, refused, done] {
            if (!context) return;
            if (refused) {
                done({false, {}, request == Request::Read ? QStringLiteral("Desktop keyring request timed out")
                                     : request == Request::Write ? QStringLiteral("Keyring write denied")
                                                                 : QStringLiteral("Keyring deletion denied")});
                return;
            }
            if (request == Request::Write) entries.insert(entry, value);
            if (request == Request::Delete) entries.remove(entry);
            done({true, request == Request::Read ? entries.value(entry) : QString(), {}});
        });
        QTimer::singleShot(0, this, [this] {
            if (!hold && !m_answers.isEmpty()) m_answers.takeFirst()();
        });
    }

    QList<std::function<void()>> m_answers;
};

// Waits until no save, clear or removal is under way (SecretStore::afterWrites).
inline bool writesSettle(SecretStore *secrets)
{
    const auto settled = std::make_shared<bool>(false);
    secrets->afterWrites([settled] { *settled = true; });
    return QTest::qWaitFor([settled] { return *settled; }, 5000);
}

#ifndef Q_OS_WIN
// The permissions that let anyone but the owner in.
inline constexpr QFile::Permissions openToOthers = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
    | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
#endif

// Compares what another Speecher process reads for the secret with
// expected: a store on a copy of the settings files as they are on disk,
// not as this process holds them unsaved, beside the same keyring. With
// restart, startup's migrations run on the copy first. Windows keeps the
// settings in a registry key every store in the process shares, so there it
// checks nothing.
inline void compareInAnotherProcess(SettingsStore &settings, SecretStore::Secret secret, const QString &expected,
                             bool restart = false)
{
#ifdef Q_OS_WIN
    Q_UNUSED(settings);
    Q_UNUSED(secret);
    Q_UNUSED(expected);
    Q_UNUSED(restart);
#else
    QTemporaryDir copy;
    const QDir root(preferencesPath(settings));
    for (QDirIterator files(root.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); files.hasNext();) {
        const QString file = files.next();
        const QString target = copy.filePath(root.relativeFilePath(file));
        QDir().mkpath(QFileInfo(target).absolutePath());
        QFile::copy(file, target);
    }
    const auto back = keepSettingsHere(settings);
    QSettings::setPath(QSettings::defaultFormat(), QSettings::UserScope, copy.path());
    QSettings::setPath(QSettings::defaultFormat(), QSettings::SystemScope, copy.path());
    if (restart) {
        migrateSavedSettings();
    }
    QCOMPARE(readSecret(SettingsStore().secrets(), secret), expected);
#endif
}

} // namespace speecher::test
