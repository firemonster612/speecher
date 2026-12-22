#pragma once

#include <QByteArray>
#include <QString>

namespace speecher {

// File first, native fallback only if auth.json is absent. Keep this selection
// through an entire resolution/refresh, even if another login changes stores.
class CodexCredentialStorage {
public:
    // The login in codexHome, or with none given the Codex CLI's: CODEX_HOME,
    // else ~/.codex, which SPEECHER_TEST_CODEX_AUTH_PATH replaces in tests.
    explicit CodexCredentialStorage(const QString &codexHome = {});
    QByteArray read(QString *error) const;
    bool canWrite(const QByteArray &bytes, QString *error) const;
    bool write(const QByteArray &bytes, QString *error) const;
    QString lockPath() const;

private:
    QString m_path;
    QByteArray m_account;
};

} // namespace speecher
