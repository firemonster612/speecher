#pragma once

#include <QByteArray>
#include <QString>

namespace speecher {

// Where the Antigravity CLI keeps its sign-in: the system keyring, unless
// AGY_CLI_FORCE_FILE_TOKEN_STORAGE turns that off or it holds none, then the
// files in ~/.gemini/antigravity-cli. Chosen once, so a renewed token goes
// back where its login came from.
class AgyTokenStorage {
public:
    AgyTokenStorage();
    // Empty when the CLI isn't signed in.
    QByteArray read() const;
    bool write(const QByteArray &bytes) const;
    // The login came from Antigravity's newer OAuth client, which keeps a
    // file of its own.
    bool unified() const { return m_unified; }

private:
    bool m_keyring = false;
    bool m_unified = false;
    QString m_path;
};

} // namespace speecher
