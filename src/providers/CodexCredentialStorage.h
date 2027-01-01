#pragma once

#include <QByteArray>
#include <QString>

namespace speecher {

// The login in a Codex home, in the store its config.toml names: auth.json,
// or the system keyring, or whichever of the two holds it. Chosen once, so a
// renewed login goes back where it came from.
class CodexCredentialStorage {
public:
    // The login in codexHome, or with none given the Codex CLI's: CODEX_HOME,
    // else ~/.codex. SPEECHER_TEST_CODEX_AUTH_PATH replaces that with a file.
    explicit CodexCredentialStorage(const QString &codexHome = {});
    QByteArray read(QString *error) const;
    // Where the home's config.toml has Codex send its requests, or empty for
    // OpenAI's own address.
    QString baseUrl() const { return m_baseUrl; }
    bool canWrite(const QByteArray &bytes, QString *error) const;
    bool write(const QByteArray &bytes, QString *error) const;
    // What Codex locks while it saves, in the order it locks them. An older
    // Codex takes the first alone.
    QString homeLockPath() const;
    QString fileLockPath() const;
    // The login is in the macOS Keychain, where a write by anyone else would
    // cost Codex its access to it.
    bool codexMustWrite() const;

private:
    QString m_path;
    QString m_baseUrl;
    // The keyring entry, when the login is there.
    QByteArray m_account;
    // Why this store can't be read.
    QString m_problem;
};

} // namespace speecher
